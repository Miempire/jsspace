#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

// glew.h 必须先于任何会引入 GL/gl.h 的 Qt 头文件。
#include <GL/glew.h>

#include "live2d_window.h"

#include "../crash_handler.h"

#include <QDir>
#include <QFileInfo>
#include <QHideEvent>
#include <QJsonArray>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QPainter>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSurfaceFormat>
#include <QTimer>
#include <QtDebug>

#include <cmath>

namespace {

/// glew 只需要初始化一次：所有离屏上下文来自同一个驱动。
bool ensureGlew()
{
    static bool ready = false;
    static bool failed = false;
    if (ready) {
        return true;
    }
    if (failed) {
        return false;
    }

    glewExperimental = GL_TRUE;
    const GLenum status = glewInit();
    // GLEW 初始化会故意留下一个 GL_INVALID_ENUM，清空避免影响后续判断。
    while (glGetError() != GL_NO_ERROR) {
    }
    if (status != GLEW_OK) {
        failed = true;
        live2dTraceLog(QStringLiteral("glewInit 失败：%1")
                           .arg(QString::fromLatin1(
                               reinterpret_cast<const char *>(glewGetErrorString(status)))));
        return false;
    }
    if (!glGenTextures || !glTexImage2D || !glBindTexture || !glDrawElements
        || !glCreateShader || !glUseProgram) {
        failed = true;
        live2dTraceLog(QStringLiteral("当前 OpenGL 环境缺少必要函数，无法渲染 Live2D"));
        return false;
    }
    ready = true;
    return true;
}

/// 进程级共享的离屏 GL 上下文。
///
/// Cubism 的着色器程序是进程级单例，属于创建它们的那个上下文；
/// 每个窗口各建一个上下文的话，第一个窗口关闭 → 上下文销毁 → 程序对象失效，
/// 再召唤时新上下文里那些 id 已作废，SDK 又认为"生成过"不会重建，
/// 于是只剩 GL_INVALID_OPERATION(No active program)、画面空白。
struct SharedGl
{
    QOpenGLContext *context = nullptr;
    QOffscreenSurface *surface = nullptr;
    bool ready = false;
    bool failed = false;
};

SharedGl &sharedGl()
{
    static SharedGl state;
    return state;
}

/// GL 调试回调：把"哪个调用非法"直接写进日志，比只看错误码有用得多。
void GLAPIENTRY live2dGlDebug(GLenum source, GLenum type, GLuint id, GLenum severity,
                              GLsizei length, const GLchar *message, const void *userParam)
{
    Q_UNUSED(source);
    Q_UNUSED(id);
    Q_UNUSED(length);
    Q_UNUSED(userParam);
    if (type != GL_DEBUG_TYPE_ERROR && severity != GL_DEBUG_SEVERITY_HIGH) {
        return;
    }
    live2dTraceLog(QStringLiteral("GLDBG: %1")
                       .arg(QString::fromLatin1(message ? message : "(无消息)")));
}

/// 缩略后扫 alpha：判断这一帧到底有没有画上东西。
bool imageHasContent(const QImage &image)
{
    if (image.isNull()) {
        return false;
    }
    const QImage small = image.scaled(48, 48, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < small.height(); ++y) {
        const auto *line = reinterpret_cast<const QRgb *>(small.constScanLine(y));
        for (int x = 0; x < small.width(); ++x) {
            if (qAlpha(line[x]) > 8) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

Live2DCanvas::Live2DCanvas(QWidget *parent)
    : QWidget(parent)
{
    // 画布本身不画背景，透明区域交给顶层窗口合成。
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAutoFillBackground(false);

    m_timer = new QTimer(this);
    m_timer->setInterval(16);
    // 精确计时：默认的粗粒度定时器会让帧间隔抖动，看起来一顿一顿。
    m_timer->setTimerType(Qt::PreciseTimer);
    connect(m_timer, &QTimer::timeout, this, [this]() { renderFrame(); });

    // 存活看门狗：窗口被隐藏、页面切换、显示器休眠之后，渲染定时器
    // 有可能停在停止状态而没人再启动它（hideEvent 会 stop），
    // 表现为「桌宠还在但不动了」。这里每 2 秒兜一次底。
    m_watchdog = new QTimer(this);
    m_watchdog->setInterval(2000);
    connect(m_watchdog, &QTimer::timeout, this, [this]() {
        if (isVisible() && m_loaded && !m_timer->isActive()) {
            live2dTraceLog(QStringLiteral("看门狗：渲染定时器停了，重新启动"));
            m_timer->start();
        }
    });
    m_watchdog->start();
}

Live2DCanvas::~Live2DCanvas()
{
    m_timer->stop();
    releaseGl();
}

bool Live2DCanvas::isRendering() const
{
    return m_timer && m_timer->isActive();
}

void Live2DCanvas::kick()
{
    if (!m_loaded) {
        return;
    }
    if (!m_timer->isActive()) {
        m_timer->start();
    }
    renderFrame();
}

void Live2DCanvas::setModelPath(const QString &path)
{
    m_path = path;
}

bool Live2DCanvas::ensureGl()
{
    if (m_glReady) {
        return true;
    }

    SharedGl &shared = sharedGl();
    if (shared.ready) {
        m_context = shared.context;
        m_surface = shared.surface;
        m_glReady = true;
        return true;
    }
    if (shared.failed) {
        m_error = QStringLiteral("OpenGL 上下文不可用");
        return false;
    }

    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setAlphaBufferSize(8);
    format.setDepthBufferSize(0);
    format.setStencilBufferSize(0);
    // Cubism 的 OpenGLES2 渲染器用的是 GLSL 1.20，必须跑在兼容（非 core）配置下，
    // 否则 glDrawElements 会报 GL_INVALID_OPERATION。
    format.setVersion(2, 1);
    format.setProfile(QSurfaceFormat::CompatibilityProfile);

    shared.surface = new QOffscreenSurface();
    shared.surface->setFormat(format);
    shared.surface->create();
    if (!shared.surface->isValid()) {
        shared.failed = true;
        m_error = QStringLiteral("无法创建离屏 OpenGL 表面");
        live2dTraceLog(m_error);
        return false;
    }

    shared.context = new QOpenGLContext();
    shared.context->setFormat(format);
    if (!shared.context->create()) {
        shared.failed = true;
        m_error = QStringLiteral("无法创建 OpenGL 上下文");
        live2dTraceLog(m_error);
        return false;
    }
    if (!shared.context->makeCurrent(shared.surface)) {
        shared.failed = true;
        m_error = QStringLiteral("无法激活 OpenGL 上下文");
        live2dTraceLog(m_error);
        return false;
    }
    m_context = shared.context;
    m_surface = shared.surface;

    const bool glewOk = ensureGlew();
    if (glewOk) {
        // 打开 KHR_debug：非法调用会带着函数名进日志。
        if (glDebugMessageCallback) {
            glEnable(GL_DEBUG_OUTPUT);
            glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
            glDebugMessageCallback(live2dGlDebug, nullptr);
            live2dTraceLog(QStringLiteral("已启用 GL 调试回调"));
        }
    }
    if (glewOk) {
        const auto *vendor = reinterpret_cast<const char *>(glGetString(GL_VENDOR));
        const auto *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
        const auto *version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
        const auto *glsl = reinterpret_cast<const char *>(glGetString(GL_SHADING_LANGUAGE_VERSION));
        const QSurfaceFormat actual = m_context->format();
        live2dTraceLog(QStringLiteral("GL（离屏）：%1 | %2 | %3 | GLSL %4 | profile=%5 ver=%6.%7")
                           .arg(vendor ? QString::fromLatin1(vendor) : QStringLiteral("?"),
                                renderer ? QString::fromLatin1(renderer) : QStringLiteral("?"),
                                version ? QString::fromLatin1(version) : QStringLiteral("?"),
                                glsl ? QString::fromLatin1(glsl) : QStringLiteral("?"))
                           .arg(static_cast<int>(actual.profile()))
                           .arg(actual.majorVersion())
                           .arg(actual.minorVersion()));
        // 渲染器按相对路径读着色器：把工作目录和可读性一起记下来。
        const QString shader = QStringLiteral("FrameworkShaders/VertShaderSrc.vert");
        live2dTraceLog(QStringLiteral("工作目录=%1 着色器可读=%2")
                           .arg(QDir::currentPath())
                           .arg(QFileInfo::exists(shader) ? QStringLiteral("是")
                                                          : QStringLiteral("否")));
    }
    shared.context->doneCurrent();

    if (!glewOk) {
        shared.failed = true;
        m_error = QStringLiteral("当前 OpenGL 环境缺少必要函数，无法渲染 Live2D");
        return false;
    }
    shared.ready = true;
    m_glReady = true;
    return true;
}

bool Live2DCanvas::ensureFramebuffer()
{
    // 按物理像素渲染：150% 缩放下若用逻辑像素，画面会被 QPainter 放大，糊且显得不跟手。
    const qreal dpr = devicePixelRatioF();
    const int w = qMax(1, qRound(width() * dpr));
    const int h = qMax(1, qRound(height() * dpr));
    if (m_fbo && m_fbo->width() == w && m_fbo->height() == h) {
        return true;
    }
    QOpenGLFramebufferObjectFormat format;
    format.setAttachment(QOpenGLFramebufferObject::NoAttachment);
    format.setInternalTextureFormat(GL_RGBA8);
    format.setSamples(0);
    delete m_fbo;
    m_fbo = new QOpenGLFramebufferObject(w, h, format);
    if (!m_fbo->isValid()) {
        m_error = QStringLiteral("无法创建离屏帧缓冲");
        live2dTraceLog(m_error);
        delete m_fbo;
        m_fbo = nullptr;
        return false;
    }
    m_model.resize(w, h);
    return true;
}

void Live2DCanvas::loadModel()
{
    if (m_loaded) {
        return;
    }
    if (m_path.isEmpty()) {
        m_error = QStringLiteral("未指定模型文件");
        return;
    }
    if (!ensureGl()) {
        return;
    }
    if (!m_context->makeCurrent(m_surface)) {
        m_error = QStringLiteral("无法激活 OpenGL 上下文");
        live2dTraceLog(m_error);
        return;
    }
    if (!ensureFramebuffer()) {
        m_context->doneCurrent();
        return;
    }

    live2dTraceLog(QStringLiteral("画布加载（离屏）：%1 物理 %2x%3 dpr=%4")
                       .arg(m_path)
                       .arg(m_fbo->width())
                       .arg(m_fbo->height())
                       .arg(devicePixelRatioF()));
    QString error;
    const bool ok = m_model.load(m_path, m_fbo->width(), m_fbo->height(), &error);
    m_context->doneCurrent();
    if (!ok) {
        m_error = error;
        live2dTraceLog(QStringLiteral("画布加载失败：%1").arg(error));
        return;
    }

    m_loaded = true;
    m_clock.start();
    m_lastMs = m_clock.elapsed();
    m_timer->start();
    live2dTraceLog(QStringLiteral("画布就绪，开始出帧"));
    renderFrame();
}

void Live2DCanvas::renderFrame()
{
    if (!m_loaded || !m_context || !m_surface) {
        return;
    }
    // 两条渲染路径都出不了图时别再空转，也不要刷日志。
    if (m_renderMode == 2) {
        return;
    }
    if (!m_context->makeCurrent(m_surface)) {
        return;
    }
    if (!ensureFramebuffer()) {
        m_context->doneCurrent();
        return;
    }

    const int fboW = m_fbo->width();
    const int fboH = m_fbo->height();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    if (m_renderMode != 1) {
        m_fbo->bind();
    } else {
        // 兜底路径：直接画到离屏表面的默认帧缓冲。
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    glViewport(0, 0, fboW, fboH);

    if (!m_probed) {
        m_probed = true;
        // 探针一：把 FBO 清成不透明红再存图。能存出红色说明"写帧缓冲"这条路是通的。
        glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        const QString probePath =
            QDir(crashLogDir()).filePath(QStringLiteral("live2d-probe-clear.png"));
        const bool probeOk = m_fbo->toImage().save(probePath);
        live2dTraceLog(QStringLiteral("探针：清屏存图 %1 => %2；drawable=%3 纹理=%4")
                           .arg(probePath,
                                probeOk ? QStringLiteral("ok") : QStringLiteral("失败"))
                           .arg(m_model.drawableCount())
                           .arg(m_model.textureCount()));
    }

    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    // Cubism 用**客户端顶点数组**绘制（glVertexAttribPointer 传裸指针、
    // glDrawElements 传 CPU 索引）。兼容配置下只有默认 VAO(0) 允许客户端数组，
    // 绑定非零 VAO 会报 "Invalid VAO/VBO/pointer usage"，甚至崩在 NVIDIA 驱动里。
    // 所以这里必须显式绑回 0，并解绑任何 VBO。
    if (glBindVertexArray) {
        glBindVertexArray(0);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    // 确保采样从 0 号纹理单元开始（SDK 会把模型贴图绑到 TEXTURE0）。
    glActiveTexture(GL_TEXTURE0);

    const qint64 now = m_clock.elapsed();
    float delta = static_cast<float>(now - m_lastMs) / 1000.0f;
    m_lastMs = now;
    delta = qBound(0.0f, delta, 0.1f);
    GLint boundTex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTex);
    if (!m_firstFrameLogged) {
        live2dTraceLog(QStringLiteral("绘制前 TEXTURE0 绑定=%1").arg(boundTex));
    }
    m_model.update(delta);
    m_model.draw();
    if (!m_firstFrameLogged) {
        GLint afterTex = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &afterTex);
        live2dTraceLog(QStringLiteral("绘制后 TEXTURE0 绑定=%1 glError=0x%2")
                           .arg(afterTex)
                           .arg(glGetError(), 0, 16));
    }

    if (m_renderMode == 1) {
        // 默认帧缓冲回读（GL 原点在左下，需要垂直翻转）。
        QImage raw(fboW, fboH, QImage::Format_RGBA8888_Premultiplied);
        glReadPixels(0, 0, fboW, fboH, GL_RGBA, GL_UNSIGNED_BYTE, raw.bits());
        m_frame = raw.mirrored(false, true);
        if (!imageHasContent(m_frame)) {
            live2dTraceLog(QStringLiteral("默认帧缓冲回读仍是空图"));
        }
    } else {
        m_fbo->release();
        m_frame = m_fbo->toImage();
        if (!imageHasContent(m_frame) && m_renderMode == -1) {
            // 有些 SDK 版本会自己把绘制绑回默认帧缓冲，导致我们这块 FBO 永远是空的。
            // 换一条路：直接画到离屏表面的默认帧缓冲，再 glReadPixels 回读。
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glViewport(0, 0, fboW, fboH);
            glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            m_model.draw();
            QImage raw(fboW, fboH, QImage::Format_RGBA8888_Premultiplied);
            glReadPixels(0, 0, fboW, fboH, GL_RGBA, GL_UNSIGNED_BYTE, raw.bits());
            QImage fallback = raw.mirrored(false, true);
            const bool ok = imageHasContent(fallback);
            live2dTraceLog(QStringLiteral("FBO 空图，改走默认帧缓冲回读 => %1")
                               .arg(ok ? QStringLiteral("有内容") : QStringLiteral("仍为空")));
            if (ok) {
                m_renderMode = 1;
                m_frame = fallback;
            } else {
                // 两条路都画不出东西：交给日志和探针，别再每帧重试。
                m_renderMode = 2;
                live2dTraceLog(QStringLiteral("两条渲染路径都为空，停止重试（等待修复）"));
            }
        }
    }
    // 让 QPainter 知道这张图是物理像素，按逻辑尺寸贴回去即 1:1，不再二次缩放。
    m_frame.setDevicePixelRatio(devicePixelRatioF());
    m_context->doneCurrent();

    if (!m_firstFrameLogged) {
        m_firstFrameLogged = true;
        live2dTraceLog(QStringLiteral("首帧完成：%1x%2 alpha=%3")
                           .arg(m_frame.width())
                           .arg(m_frame.height())
                           .arg(m_frame.hasAlphaChannel() ? 1 : 0));
    }
    if (!m_frameDumped) {
        // 把首帧存成 PNG：能直接判断是「渲染出空图」还是「画了但没显示」。
        m_frameDumped = true;
        const QString path = QDir(crashLogDir()).filePath(QStringLiteral("live2d-frame.png"));
        const bool saved = m_frame.save(path);
        live2dTraceLog(QStringLiteral("首帧落盘：%1 => %2")
                           .arg(path, saved ? QStringLiteral("ok") : QStringLiteral("失败")));
    }
    // 由顶层窗口统一绘制（子控件绘制在分层窗口里可能不参与合成）。
    if (QWidget *host = parentWidget()) {
        host->update();
    } else {
        update();
    }
}

void Live2DCanvas::releaseGl()
{
    if (m_context && m_surface && m_context->makeCurrent(m_surface)) {
        m_model.release();
        delete m_fbo;
        m_fbo = nullptr;
        m_context->doneCurrent();
    } else {
        delete m_fbo;
        m_fbo = nullptr;
    }
    m_loaded = false;
    m_glReady = false;
    // 上下文与表面是进程级共享的：这里只放弃引用，不能删除，
    // 否则 Cubism 已生成的着色器程序会随上下文一起失效。
    m_context = nullptr;
    m_surface = nullptr;
    m_frame = QImage();
}

void Live2DCanvas::paintEvent(QPaintEvent *event)
{
    // 画布本身不落笔：帧由 Live2DWindow 在自己的 paintEvent 里统一贴，
    // 和精灵模式走同一条 backing store 路径。
    Q_UNUSED(event);
}

void Live2DCanvas::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (!m_glReady || !m_context || !m_surface) {
        return;
    }
    if (!m_context->makeCurrent(m_surface)) {
        return;
    }
    ensureFramebuffer();
    m_context->doneCurrent();
}

void Live2DCanvas::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_loaded) {
        m_timer->start();
        return;
    }
    loadModel();
}

void Live2DCanvas::hideEvent(QHideEvent *event)
{
    m_timer->stop();
    QWidget::hideEvent(event);
}

bool Live2DCanvas::playMotion(const QString &group, int index, int priority)
{
    return m_loaded && m_model.playMotion(group, index, priority);
}

QStringList Live2DCanvas::motionGroups() const
{
    return m_loaded ? m_model.motionGroups() : QStringList();
}

QStringList Live2DCanvas::expressions() const
{
    return m_loaded ? m_model.expressions() : QStringList();
}

bool Live2DCanvas::setExpression(const QString &name, bool random)
{
    if (!m_loaded) {
        return false;
    }
    if (random) {
        m_model.setRandomExpression();
        return !m_model.expressions().isEmpty();
    }
    return m_model.setExpression(name);
}

void Live2DCanvas::setLookAt(float x, float y)
{
    if (m_loaded) {
        m_model.setLookAt(x, y);
    }
}

void Live2DCanvas::setParameter(const QString &id, float value, float weight)
{
    if (m_loaded) {
        m_model.setParameter(id, value, weight);
    }
}

void Live2DCanvas::setLipSync(float value)
{
    if (m_loaded) {
        m_model.setLipSync(value);
    }
}

void Live2DCanvas::resetParameters()
{
    if (m_loaded) {
        m_model.resetParameters();
    }
}

QJsonObject Live2DCanvas::info() const
{
    QJsonObject object;
    object.insert(QStringLiteral("loaded"), m_loaded);
    object.insert(QStringLiteral("model"), m_model.modelName());
    object.insert(QStringLiteral("motions"),
                  QJsonArray::fromStringList(m_loaded ? m_model.motionGroups()
                                                      : QStringList()));
    object.insert(QStringLiteral("expressions"),
                  QJsonArray::fromStringList(m_loaded ? m_model.expressions()
                                                      : QStringList()));
    const QSize canvas = m_model.canvasSize();
    object.insert(QStringLiteral("canvasWidth"), canvas.width());
    object.insert(QStringLiteral("canvasHeight"), canvas.height());
    if (!m_error.isEmpty()) {
        object.insert(QStringLiteral("error"), m_error);
    }
    return object;
}

Live2DWindow::Live2DWindow(const QString &id, const Options &options,
                           const QString &modelJsonPath, QWidget *parent)
    : PetWindow(id, options, parent)
    , m_modelPath(modelJsonPath)
    , m_baseSize(options.size)
{
    if (m_baseSize.width() <= 0 || m_baseSize.height() <= 0) {
        m_baseSize = size();
    }

    m_canvas = new Live2DCanvas(this);
    m_canvas->setModelPath(modelJsonPath);
    m_canvas->setGeometry(rect());
    m_canvas->show();
    m_canvas->raise();
    live2dTraceLog(QStringLiteral("窗口构造完成：离屏画布已创建（%1）").arg(modelJsonPath));
    live2dTraceLog(QStringLiteral("窗口信息：%1x%2 translucent=%3")
                       .arg(size().width())
                       .arg(size().height())
                       .arg(testAttribute(Qt::WA_TranslucentBackground) ? 1 : 0));
}

Live2DWindow::~Live2DWindow() = default;

QJsonObject Live2DWindow::state() const
{
    QJsonObject object = PetWindow::state();
    object.insert(QStringLiteral("mode"), QStringLiteral("live2d"));
    object.insert(QStringLiteral("model"), QFileInfo(m_modelPath).completeBaseName());
    object.insert(QStringLiteral("loaded"), m_canvas && m_canvas->isLoaded());
    return object;
}

void Live2DWindow::scaleTo(qreal factor, int duration)
{
    const qreal scale = qBound(0.1, factor, 10.0);
    const QSize target(qMax(16, qRound(m_baseSize.width() * scale)),
                       qMax(16, qRound(m_baseSize.height() * scale)));
    if (duration <= 0) {
        resize(target);
        return;
    }
    auto *animation = new QPropertyAnimation(this, "size", this);
    animation->setDuration(duration);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    animation->setStartValue(size());
    animation->setEndValue(target);
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}

void Live2DWindow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    if (!m_canvas) {
        return;
    }
    const QImage &frame = m_canvas->frame();
    if (frame.isNull()) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(rect(), frame);
    if (!m_paintLogged) {
        m_paintLogged = true;
        live2dTraceLog(QStringLiteral("窗口首次贴帧：%1x%2 dpr=%3 窗口=%4x%5")
                           .arg(frame.width())
                           .arg(frame.height())
                           .arg(frame.devicePixelRatio())
                           .arg(width())
                           .arg(height()));
    }
}

void Live2DWindow::resizeEvent(QResizeEvent *event)
{
    if (m_canvas) {
        m_canvas->setGeometry(rect());
    }
    QWidget::resizeEvent(event);
}
