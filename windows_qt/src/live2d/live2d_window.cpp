#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

// glew.h 必须先于任何会引入 GL/gl.h 的 Qt 头文件。
#include <GL/glew.h>

#include "live2d_window.h"

#include <QFileInfo>
#include <QHideEvent>
#include <QJsonArray>
#include <QOpenGLContext>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSurfaceFormat>
#include <QTimer>
#include <QtDebug>

#include <cmath>

Live2DCanvas::Live2DCanvas(QWidget *parent)
    : QOpenGLWidget(parent)
{
    // 透明画布：输出预乘 Alpha，与 Qt 的窗口合成保持一致。
    // 注意：WA_TranslucentBackground 只能设在顶层窗口上；
    // 设在 QOpenGLWidget 上会让 Qt 走分层窗口（layered child）路径，
    // 在这类驱动上表现为「召唤即崩溃」。这里只关掉系统背景。
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setAlphaBufferSize(8);
    setFormat(format);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAutoFillBackground(false);

    m_timer = new QTimer(this);
    m_timer->setInterval(16);
    connect(m_timer, &QTimer::timeout, this, [this]() { update(); });
}

Live2DCanvas::~Live2DCanvas()
{
    m_timer->stop();
    // 上下文已经失效时不要再 makeCurrent，否则容易崩在驱动里；
    // 这时 GL 对象交给进程退出回收。
    QOpenGLContext *ctx = context();
    if (ctx && !ctx->isValid()) {
        live2dTraceLog(QStringLiteral("析构：上下文已失效，跳过 GL 释放"));
        m_loaded = false;
        return;
    }
    if (m_loaded && ctx) {
        makeCurrent();
        m_model.release();
        doneCurrent();
        m_loaded = false;
    }
}

void Live2DCanvas::setModelPath(const QString &path)
{
    m_path = path;
}

void Live2DCanvas::initializeGL()
{
    live2dTraceLog(QStringLiteral("initializeGL 进入"));
    glewExperimental = GL_TRUE;
    const GLenum status = glewInit();
    if (status != GLEW_OK) {
        m_error = QStringLiteral("OpenGL 初始化失败：")
                  + QString::fromLatin1(reinterpret_cast<const char *>(glewGetErrorString(status)));
        live2dTraceLog(m_error);
        qWarning("live2d: %s", qPrintable(m_error));
        return;
    }
    // GLEW 初始化会故意留下一个 GL_INVALID_ENUM，清空避免影响后续判断。
    while (glGetError() != GL_NO_ERROR) {
    }

    // 记下实际拿到的 GL 环境：软件渲染（llvmpipe）与显卡驱动差别巨大，
    // 出问题时这几行最有价值。
    const auto *vendor = reinterpret_cast<const char *>(glGetString(GL_VENDOR));
    const auto *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    const auto *version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    live2dTraceLog(QStringLiteral("GL：%1 | %2 | %3")
                       .arg(vendor ? QString::fromLatin1(vendor) : QStringLiteral("?"),
                            renderer ? QString::fromLatin1(renderer) : QStringLiteral("?"),
                            version ? QString::fromLatin1(version) : QStringLiteral("?")));

    // 函数指针缺失时直接放弃渲染：调用空指针就是访问冲突。
    if (!glGenTextures || !glTexImage2D || !glBindTexture || !glDrawElements
        || !glCreateShader || !glUseProgram) {
        m_error = QStringLiteral("当前 OpenGL 环境缺少必要函数，无法渲染 Live2D");
        live2dTraceLog(m_error);
        return;
    }

    connect(context(), &QOpenGLContext::aboutToBeDestroyed, this, [this]() {
        m_timer->stop();
        if (m_loaded) {
            makeCurrent();
            m_model.release();
            doneCurrent();
            m_loaded = false;
        }
        m_contextLost = true;
    });

    m_clock.start();
    m_lastMs = m_clock.elapsed();
    loadModel();
    if (m_loaded) {
        m_timer->start();
    }
}

void Live2DCanvas::loadModel()
{
    if (m_loaded || m_contextLost) {
        return;
    }
    if (m_path.isEmpty()) {
        m_error = QStringLiteral("未指定模型文件");
        return;
    }
    live2dTraceLog(QStringLiteral("画布加载：%1").arg(m_path));
    QString error;
    if (!m_model.load(m_path, qMax(1, width()), qMax(1, height()), &error)) {
        m_error = error;
        live2dTraceLog(QStringLiteral("画布加载失败：%1").arg(error));
        qWarning("live2d: %s", qPrintable(error));
        return;
    }
    m_loaded = true;
    live2dTraceLog(QStringLiteral("画布就绪，等待首帧"));
}

void Live2DCanvas::paintGL()
{
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!m_loaded || m_contextLost) {
        if (!m_paintLogged) {
            m_paintLogged = true;
            live2dTraceLog(QStringLiteral("首帧：模型未加载，只清屏"));
        }
        return;
    }
    if (!m_paintLogged) {
        m_paintLogged = true;
        live2dTraceLog(QStringLiteral("首帧：开始绘制模型"));
    }

    const qint64 now = m_clock.elapsed();
    float delta = static_cast<float>(now - m_lastMs) / 1000.0f;
    m_lastMs = now;
    delta = qBound(0.0f, delta, 0.1f);
    m_model.update(delta);
    m_model.draw();
}

void Live2DCanvas::resizeGL(int width, int height)
{
    m_model.resize(qMax(1, width), qMax(1, height));
}

void Live2DCanvas::showEvent(QShowEvent *event)
{
    QOpenGLWidget::showEvent(event);
    if (m_loaded) {
        m_timer->start();
    }
}

void Live2DCanvas::hideEvent(QHideEvent *event)
{
    m_timer->stop();
    QOpenGLWidget::hideEvent(event);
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
    live2dTraceLog(QStringLiteral("窗口构造完成：画布已创建（%1）").arg(modelJsonPath));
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
    // 窗口内容由 OpenGL 画布绘制，这里不画占位图。
    Q_UNUSED(event);
}

void Live2DWindow::resizeEvent(QResizeEvent *event)
{
    if (m_canvas) {
        m_canvas->setGeometry(rect());
    }
    QWidget::resizeEvent(event);
}
