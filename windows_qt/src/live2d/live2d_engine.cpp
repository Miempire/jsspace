// Live2D Cubism 模型封装。参考官方 OpenGL 示例（LAppModel）的加载/更新流程，
// 但只保留客户端需要的最小实现。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "live2d_engine.h"

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPair>
#include <QRandomGenerator>
#include <QVector>
#include <QtDebug>

#include <cstring>

#include <GL/glew.h>

#include <CubismFramework.hpp>
#include <CubismModelSettingJson.hpp>
#include <Effect/CubismBreath.hpp>
#include <Effect/CubismEyeBlink.hpp>
#include <Effect/CubismLook.hpp>
#include <Effect/CubismPose.hpp>
#include <ICubismModelSetting.hpp>
#include <Id/CubismIdManager.hpp>
#include <Math/CubismMatrix44.hpp>
#include <Math/CubismModelMatrix.hpp>
#include <Math/CubismTargetPoint.hpp>
#include <Model/CubismUserModel.hpp>
#include <Motion/CubismMotion.hpp>
#include <Motion/CubismMotionManager.hpp>
#include <Physics/CubismPhysics.hpp>
#include <Rendering/OpenGL/CubismRenderer_OpenGLES2.hpp>

namespace {

/// Cubism 框架要求的内存分配器，直接用 CRT 的 malloc/free。
class CubismAllocator : public Csm::ICubismAllocator
{
public:
    void *Allocate(const Csm::csmSizeType size) override
    {
        return malloc(size);
    }

    void Deallocate(void *memory) override
    {
        free(memory);
    }

    void *AllocateAligned(const Csm::csmSizeType size, const Csm::csmUint32 alignment) override
    {
        size_t offset = alignment - 1 + sizeof(void *);
        void *allocation = Allocate(size + static_cast<Csm::csmUint32>(offset));
        if (!allocation) {
            return nullptr;
        }
        size_t aligned = reinterpret_cast<size_t>(allocation) + sizeof(void *);
        const size_t shift = aligned % alignment;
        if (shift) {
            aligned += alignment - shift;
        }
        auto **preamble = reinterpret_cast<void **>(aligned);
        preamble[-1] = allocation;
        return reinterpret_cast<void *>(aligned);
    }

    void DeallocateAligned(void *alignedMemory) override
    {
        auto **preamble = static_cast<void **>(alignedMemory);
        Deallocate(preamble[-1]);
    }
};

void live2dLog(const Csm::csmChar *message)
{
    qWarning("live2d: %s", message ? message : "");
}

/// 框架全局只需启动一次，进程退出时统一释放。
bool ensureFramework(QString *error)
{
    static bool ready = false;
    if (ready) {
        return true;
    }
    static CubismAllocator allocator;
    Csm::CubismFramework::Option option;
    option.LogFunction = live2dLog;
    option.LoggingLevel = Csm::CubismFramework::Option::LogLevel_Warning;
    option.LoadFileFunction = nullptr;
    option.ReleaseBytesFunction = nullptr;
    if (!Csm::CubismFramework::StartUp(&allocator, &option)) {
        if (error) {
            *error = QStringLiteral("Live2D 框架初始化失败");
        }
        return false;
    }
    Csm::CubismFramework::Initialize();
    ready = true;
    return true;
}

QByteArray readFile(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("无法读取文件：") + path;
        }
        return {};
    }
    return file.readAll();
}

Csm::CubismIdHandle idOf(const char *name)
{
    return Csm::CubismFramework::GetIdManager()->GetId(name);
}

} // namespace

class Live2DModelImpl : public Csm::CubismUserModel
{
public:
    ~Live2DModelImpl() override { cleanup(); }

    bool load(const QString &jsonPath, int width, int height, QString *error);
    void cleanup();

    void updateModel(float deltaTimeSeconds);
    void drawModel();

    bool playMotion(const QString &group, int index, int priority);
    QStringList motionGroups() const;
    QStringList expressionNames() const;
    bool setExpression(const QString &name);
    void setRandomExpression();
    void setLookAt(float x, float y);
    void setParameter(const QString &id, float value, float weight);
    float parameter(const QString &id) const;
    void resetParameters();
    void setLipSync(float value) { m_lipSync = value; }

    void resize(int width, int height);
    QSize canvasSize() const;
    QString modelName() const { return m_modelName; }

private:
    void setupModel(Csm::ICubismModelSetting *setting);
    bool setupTextures(QString *error);
    void preloadMotionGroup(const QString &group);
    bool startMotion(const QString &group, int index, int priority);
    void startRandomIdle();

    Csm::ICubismModelSetting *m_setting = nullptr;
    QString m_homeDir;
    QString m_modelFile;
    QString m_modelName;
    float m_userTimeSeconds = 0.0f;
    bool m_motionUpdated = false;
    Csm::csmVector<Csm::CubismIdHandle> m_eyeBlinkIds;
    Csm::csmVector<Csm::CubismIdHandle> m_lipSyncIds;
    QMap<QString, Csm::ACubismMotion *> m_motions;
    QMap<QString, Csm::ACubismMotion *> m_expressions;
    QVector<GLuint> m_textures;
    QMap<QString, QPair<float, float>> m_customParameters;
    int m_width = 1;
    int m_height = 1;
    float m_lipSync = -1.0f;
    const Csm::CubismIdHandle m_idAngleX = nullptr;
    const Csm::CubismIdHandle m_idAngleY = nullptr;
    const Csm::CubismIdHandle m_idAngleZ = nullptr;
    const Csm::CubismIdHandle m_idBodyAngleX = nullptr;
    const Csm::CubismIdHandle m_idEyeBallX = nullptr;
    const Csm::CubismIdHandle m_idEyeBallY = nullptr;
    const Csm::CubismIdHandle m_idBreath = nullptr;
};

bool Live2DModelImpl::load(const QString &jsonPath, int width, int height, QString *error)
{
    if (!ensureFramework(error)) {
        return false;
    }
    const QFileInfo info(jsonPath);
    if (!info.exists()) {
        if (error) {
            *error = QStringLiteral("模型文件不存在：") + jsonPath;
        }
        return false;
    }

    m_homeDir = info.absolutePath();
    m_modelFile = info.fileName();
    m_modelName = info.completeBaseName();
    if (m_modelName.endsWith(QStringLiteral(".model3"))) {
        m_modelName.chop(7);
    }

    const QByteArray json = readFile(info.absoluteFilePath(), error);
    if (json.isEmpty()) {
        return false;
    }

    m_setting = new Csm::CubismModelSettingJson(
        reinterpret_cast<const Csm::csmByte *>(json.constData()),
        static_cast<Csm::csmSizeInt>(json.size()));
    if (!m_setting) {
        if (error) {
            *error = QStringLiteral("解析 model3.json 失败");
        }
        return false;
    }

    setupModel(m_setting);
    if (!GetModel()) {
        if (error) {
            *error = QStringLiteral("moc3 模型加载失败");
        }
        return false;
    }

    m_width = qMax(1, width);
    m_height = qMax(1, height);
    CreateRenderer(static_cast<Csm::csmUint32>(m_width),
                   static_cast<Csm::csmUint32>(m_height));
    if (!setupTextures(error)) {
        return false;
    }
    return true;
}

void Live2DModelImpl::setupModel(Csm::ICubismModelSetting *setting)
{
    _updating = true;
    _initialized = false;

    QString path;

    // ---- moc3 ----
    if (strcmp(setting->GetModelFileName(), "") != 0) {
        path = m_homeDir + QLatin1Char('/') + QString::fromUtf8(setting->GetModelFileName());
        const QByteArray buffer = readFile(path, nullptr);
        if (!buffer.isEmpty()) {
            LoadModel(reinterpret_cast<const Csm::csmByte *>(buffer.constData()),
                      static_cast<Csm::csmSizeInt>(buffer.size()));
        }
    }
    if (!GetModel()) {
        return;
    }

    // ---- 表情 ----
    const int expressionCount = setting->GetExpressionCount();
    for (int i = 0; i < expressionCount; ++i) {
        const QString name = QString::fromUtf8(setting->GetExpressionName(i));
        const QString file = m_homeDir + QLatin1Char('/')
                             + QString::fromUtf8(setting->GetExpressionFileName(i));
        const QByteArray buffer = readFile(file, nullptr);
        if (buffer.isEmpty()) {
            continue;
        }
        Csm::ACubismMotion *motion = LoadExpression(
            reinterpret_cast<const Csm::csmByte *>(buffer.constData()),
            static_cast<Csm::csmSizeInt>(buffer.size()),
            name.toStdString().c_str());
        if (motion) {
            if (Csm::ACubismMotion *old = m_expressions.value(name, nullptr)) {
                Csm::ACubismMotion::Delete(old);
            }
            m_expressions.insert(name, motion);
        }
    }

    // ---- 物理 ----
    if (strcmp(setting->GetPhysicsFileName(), "") != 0) {
        path = m_homeDir + QLatin1Char('/') + QString::fromUtf8(setting->GetPhysicsFileName());
        const QByteArray buffer = readFile(path, nullptr);
        if (!buffer.isEmpty()) {
            LoadPhysics(reinterpret_cast<const Csm::csmByte *>(buffer.constData()),
                        static_cast<Csm::csmSizeInt>(buffer.size()));
        }
    }

    // ---- 姿势 ----
    if (strcmp(setting->GetPoseFileName(), "") != 0) {
        path = m_homeDir + QLatin1Char('/') + QString::fromUtf8(setting->GetPoseFileName());
        const QByteArray buffer = readFile(path, nullptr);
        if (!buffer.isEmpty()) {
            LoadPose(reinterpret_cast<const Csm::csmByte *>(buffer.constData()),
                     static_cast<Csm::csmSizeInt>(buffer.size()));
        }
    }

    // ---- 眨眼 ----
    if (setting->GetEyeBlinkParameterCount() > 0) {
        _eyeBlink = Csm::CubismEyeBlink::Create(setting);
    }

    // ---- 呼吸 ----
    m_idAngleX = idOf("ParamAngleX");
    m_idAngleY = idOf("ParamAngleY");
    m_idAngleZ = idOf("ParamAngleZ");
    m_idBodyAngleX = idOf("ParamBodyAngleX");
    m_idEyeBallX = idOf("ParamEyeBallX");
    m_idEyeBallY = idOf("ParamEyeBallY");
    m_idBreath = idOf("ParamBreath");

    _breath = Csm::CubismBreath::Create();
    if (_breath) {
        Csm::csmVector<Csm::CubismBreath::BreathParameterData> parameters;
        parameters.PushBack(Csm::CubismBreath::BreathParameterData(m_idAngleX, 0.0f, 15.0f, 6.5345f, 0.5f));
        parameters.PushBack(Csm::CubismBreath::BreathParameterData(m_idAngleY, 0.0f, 8.0f, 3.5345f, 0.5f));
        parameters.PushBack(Csm::CubismBreath::BreathParameterData(m_idAngleZ, 0.0f, 10.0f, 5.5345f, 0.5f));
        parameters.PushBack(Csm::CubismBreath::BreathParameterData(m_idBodyAngleX, 0.0f, 4.0f, 15.5345f, 0.5f));
        parameters.PushBack(Csm::CubismBreath::BreathParameterData(m_idBreath, 0.5f, 0.5f, 3.2345f, 0.5f));
        _breath->SetParameters(parameters);
    }

    // ---- 用户数据 ----
    if (strcmp(setting->GetUserDataFile(), "") != 0) {
        path = m_homeDir + QLatin1Char('/') + QString::fromUtf8(setting->GetUserDataFile());
        const QByteArray buffer = readFile(path, nullptr);
        if (!buffer.isEmpty()) {
            LoadUserData(reinterpret_cast<const Csm::csmByte *>(buffer.constData()),
                         static_cast<Csm::csmSizeInt>(buffer.size()));
        }
    }

    // ---- 眨眼 / 口型参数 ----
    for (int i = 0; i < setting->GetEyeBlinkParameterCount(); ++i) {
        m_eyeBlinkIds.PushBack(setting->GetEyeBlinkParameterId(i));
    }
    for (int i = 0; i < setting->GetLipSyncParameterCount(); ++i) {
        m_lipSyncIds.PushBack(setting->GetLipSyncParameterId(i));
    }

    // ---- 视线 ----
    _look = Csm::CubismLook::Create();
    if (_look) {
        Csm::csmVector<Csm::CubismLook::LookParameterData> parameters;
        parameters.PushBack(Csm::CubismLook::LookParameterData(m_idAngleX, 30.0f));
        parameters.PushBack(Csm::CubismLook::LookParameterData(m_idAngleY, 0.0f, 30.0f));
        parameters.PushBack(Csm::CubismLook::LookParameterData(m_idAngleZ, 0.0f, 0.0f, -30.0f));
        parameters.PushBack(Csm::CubismLook::LookParameterData(m_idBodyAngleX, 10.0f));
        parameters.PushBack(Csm::CubismLook::LookParameterData(m_idEyeBallX, 1.0f));
        parameters.PushBack(Csm::CubismLook::LookParameterData(m_idEyeBallY, 0.0f, 1.0f));
        _look->SetParameters(parameters);
    }

    // ---- 版面 ----
    if (_modelMatrix) {
        Csm::csmMap<Csm::csmString, Csm::csmFloat32> layout;
        setting->GetLayoutMap(layout);
        _modelMatrix->SetupFromLayout(layout);
    }

    _model->SaveParameters();

    for (int i = 0; i < setting->GetMotionGroupCount(); ++i) {
        preloadMotionGroup(QString::fromUtf8(setting->GetMotionGroupName(i)));
    }

    _motionManager->StopAllMotions();

    _updating = false;
    _initialized = true;
}

void Live2DModelImpl::preloadMotionGroup(const QString &group)
{
    if (!m_setting) {
        return;
    }
    const int count = m_setting->GetMotionCount(group.toStdString().c_str());
    for (int i = 0; i < count; ++i) {
        const QString key = QStringLiteral("%1_%2").arg(group).arg(i);
        const QString file = m_homeDir + QLatin1Char('/')
                             + QString::fromUtf8(m_setting->GetMotionFileName(
                                   group.toStdString().c_str(), i));
        const QByteArray buffer = readFile(file, nullptr);
        if (buffer.isEmpty()) {
            continue;
        }
        auto *motion = static_cast<Csm::CubismMotion *>(LoadMotion(
            reinterpret_cast<const Csm::csmByte *>(buffer.constData()),
            static_cast<Csm::csmSizeInt>(buffer.size()),
            key.toStdString().c_str(), nullptr, nullptr, m_setting,
            group.toStdString().c_str(), i));
        if (!motion) {
            continue;
        }
        motion->SetEffectIds(m_eyeBlinkIds, m_lipSyncIds);
        if (Csm::ACubismMotion *old = m_motions.value(key, nullptr)) {
            Csm::ACubismMotion::Delete(old);
        }
        m_motions.insert(key, motion);
    }
}

bool Live2DModelImpl::setupTextures(QString *error)
{
    auto *renderer = GetRenderer<Csm::Rendering::CubismRenderer_OpenGLES2>();
    if (!renderer) {
        if (error) {
            *error = QStringLiteral("创建 Live2D 渲染器失败");
        }
        return false;
    }
    renderer->IsPremultipliedAlpha(true);

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    const int textureCount = m_setting->GetTextureCount();
    for (int i = 0; i < textureCount; ++i) {
        const char *name = m_setting->GetTextureFileName(i);
        if (!name || strcmp(name, "") == 0) {
            continue;
        }
        const QString path = m_homeDir + QLatin1Char('/') + QString::fromUtf8(name);
        QImage image(path);
        if (image.isNull()) {
            continue;
        }
        image = image.convertToFormat(QImage::Format_RGBA8888);

        GLuint texture = 0;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, image.width(), image.height(), 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, image.constBits());
        m_textures.append(texture);
        renderer->BindTexture(static_cast<Csm::csmUint32>(i), texture);
    }
    return true;
}

void Live2DModelImpl::cleanup()
{
    // 先停掉队列，避免管理器析构时仍引用即将删除的动作对象。
    if (_motionManager) {
        _motionManager->StopAllMotions();
    }
    if (_expressionManager) {
        _expressionManager->StopAllMotions();
    }

    for (GLuint texture : m_textures) {
        glDeleteTextures(1, &texture);
    }
    m_textures.clear();

    for (Csm::ACubismMotion *motion : m_motions) {
        Csm::ACubismMotion::Delete(motion);
    }
    m_motions.clear();
    for (Csm::ACubismMotion *motion : m_expressions) {
        Csm::ACubismMotion::Delete(motion);
    }
    m_expressions.clear();

    delete m_setting;
    m_setting = nullptr;
}

void Live2DModelImpl::updateModel(float deltaTimeSeconds)
{
    if (!GetModel()) {
        return;
    }
    m_userTimeSeconds += deltaTimeSeconds;
    m_motionUpdated = false;

    _model->LoadParameters();
    if (_motionManager->IsFinished()) {
        startRandomIdle();
    } else {
        m_motionUpdated = _motionManager->UpdateMotion(_model, deltaTimeSeconds);
    }
    _model->SaveParameters();

    // 与官方示例的更新顺序一致：眨眼 → 表情 → 视线 → 呼吸 → 物理 → 姿势。
    if (_eyeBlink && !m_motionUpdated) {
        _eyeBlink->UpdateParameters(_model, deltaTimeSeconds);
    }
    if (_expressionManager) {
        _expressionManager->UpdateMotion(_model, deltaTimeSeconds);
    }
    if (_look && _dragManager) {
        _dragManager->Update(deltaTimeSeconds);
        _look->UpdateParameters(_model, _dragManager->GetX(), _dragManager->GetY());
    }
    if (_breath) {
        _breath->UpdateParameters(_model, deltaTimeSeconds);
    }
    if (_physics) {
        _physics->Evaluate(_model, deltaTimeSeconds);
    }
    if (_pose) {
        _pose->UpdateParameters(_model, deltaTimeSeconds);
    }

    // 口型与自定义参数覆盖动作结果。
    if (m_lipSync >= 0.0f) {
        for (Csm::csmUint32 i = 0; i < m_lipSyncIds.GetSize(); ++i) {
            _model->SetParameterValue(m_lipSyncIds[i], m_lipSync, 1.0f);
        }
    }
    for (auto it = m_customParameters.cbegin(); it != m_customParameters.cend(); ++it) {
        _model->SetParameterValue(idOf(it.key().toStdString().c_str()),
                                  it.value().first, it.value().second);
    }

    _model->Update();
}

void Live2DModelImpl::drawModel()
{
    if (!GetModel() || !_modelMatrix) {
        return;
    }
    auto *renderer = GetRenderer<Csm::Rendering::CubismRenderer_OpenGLES2>();
    if (!renderer) {
        return;
    }

    Csm::CubismMatrix44 projection;
    if (m_width >= m_height) {
        projection.Scale(1.0f, static_cast<float>(m_height) / static_cast<float>(m_width));
    } else {
        projection.Scale(static_cast<float>(m_width) / static_cast<float>(m_height), 1.0f);
    }
    projection.MultiplyByMatrix(_modelMatrix);
    renderer->SetMvpMatrix(&projection);
    renderer->DrawModel();
}

bool Live2DModelImpl::playMotion(const QString &group, int index, int priority)
{
    if (!m_setting || !_motionManager) {
        return false;
    }
    const QByteArray groupBytes = group.toUtf8();
    const int count = m_setting->GetMotionCount(groupBytes.constData());
    if (count <= 0) {
        return false;
    }
    int no = index;
    if (no < 0) {
        no = QRandomGenerator::global()->bounded(count);
    }
    if (no >= count) {
        no = count - 1;
    }
    return startMotion(group, no, priority);
}

bool Live2DModelImpl::startMotion(const QString &group, int index, int priority)
{
    const QString key = QStringLiteral("%1_%2").arg(group).arg(index);
    auto *motion = static_cast<Csm::CubismMotion *>(m_motions.value(key, nullptr));
    if (!motion) {
        return false;
    }

    const int prio = qBound(0, priority, 3);
    if (prio == 3) {
        _motionManager->SetReservePriority(prio);
    } else if (!_motionManager->ReserveMotion(prio)) {
        return false;
    }
    const Csm::CubismMotionQueueEntryHandle handle =
        _motionManager->StartMotionPriority(motion, false, prio);
    return handle != Csm::InvalidMotionQueueEntryHandleValue;
}

void Live2DModelImpl::startRandomIdle()
{
    if (!m_setting) {
        return;
    }
    const int count = m_setting->GetMotionCount("Idle");
    if (count <= 0) {
        return;
    }
    const int no = QRandomGenerator::global()->bounded(count);
    startMotion(QStringLiteral("Idle"), no, 1);
}

QStringList Live2DModelImpl::motionGroups() const
{
    QStringList result;
    if (!m_setting) {
        return result;
    }
    for (int i = 0; i < m_setting->GetMotionGroupCount(); ++i) {
        const char *name = m_setting->GetMotionGroupName(i);
        result.append(QStringLiteral("%1:%2")
                          .arg(QString::fromUtf8(name))
                          .arg(m_setting->GetMotionCount(name)));
    }
    return result;
}

QStringList Live2DModelImpl::expressionNames() const
{
    QStringList result;
    if (!m_setting) {
        return result;
    }
    for (int i = 0; i < m_setting->GetExpressionCount(); ++i) {
        result.append(QString::fromUtf8(m_setting->GetExpressionName(i)));
    }
    return result;
}

bool Live2DModelImpl::setExpression(const QString &name)
{
    Csm::ACubismMotion *motion = m_expressions.value(name, nullptr);
    if (!motion || !_expressionManager) {
        return false;
    }
    _expressionManager->StartMotion(motion, false);
    return true;
}

void Live2DModelImpl::setRandomExpression()
{
    if (m_expressions.isEmpty()) {
        return;
    }
    const int index = QRandomGenerator::global()->bounded(m_expressions.size());
    setExpression(m_expressions.keys().at(index));
}

void Live2DModelImpl::setLookAt(float x, float y)
{
    if (_dragManager) {
        _dragManager->Set(qBound(-1.0f, x, 1.0f), qBound(-1.0f, y, 1.0f));
    }
}

void Live2DModelImpl::setParameter(const QString &id, float value, float weight)
{
    if (id.isEmpty()) {
        return;
    }
    m_customParameters.insert(id, QPair<float, float>(value, qBound(0.0f, weight, 1.0f)));
}

float Live2DModelImpl::parameter(const QString &id) const
{
    if (!GetModel() || id.isEmpty()) {
        return 0.0f;
    }
    return _model->GetParameterValue(idOf(id.toStdString().c_str()));
}

void Live2DModelImpl::resetParameters()
{
    m_customParameters.clear();
    m_lipSync = -1.0f;
}

void Live2DModelImpl::resize(int width, int height)
{
    m_width = qMax(1, width);
    m_height = qMax(1, height);
    if (auto *renderer = GetRenderer<Csm::Rendering::CubismRenderer_OpenGLES2>()) {
        renderer->SetRenderTargetSize(static_cast<Csm::csmUint32>(m_width),
                                      static_cast<Csm::csmUint32>(m_height));
    }
}

QSize Live2DModelImpl::canvasSize() const
{
    if (!GetModel()) {
        return {};
    }
    return QSize(qRound(GetModel()->GetCanvasWidth()),
                 qRound(GetModel()->GetCanvasHeight()));
}

// ---------------------------------------------------------------------------
// Live2DModel（对外封装）
// ---------------------------------------------------------------------------
Live2DModel::Live2DModel() = default;

Live2DModel::~Live2DModel()
{
    // 正常销毁由 Live2DCanvas 在上下文就绪时调用 release()；
    // 这里兜底释放（没有上下文时只能释放非 GL 资源）。
    if (m_impl) {
        delete m_impl;
        m_impl = nullptr;
    }
}

bool Live2DModel::load(const QString &modelJsonPath, int width, int height, QString *error)
{
    release();
    auto *impl = new Live2DModelImpl();
    QString message;
    if (!impl->load(modelJsonPath, width, height, &message)) {
        delete impl;
        if (error) {
            *error = message.isEmpty() ? QStringLiteral("Live2D 模型加载失败") : message;
        }
        return false;
    }
    m_impl = impl;
    return true;
}

void Live2DModel::release()
{
    delete m_impl;
    m_impl = nullptr;
}

bool Live2DModel::isLoaded() const
{
    return m_impl != nullptr;
}

void Live2DModel::resize(int width, int height)
{
    if (m_impl) {
        m_impl->resize(width, height);
    }
}

QSize Live2DModel::canvasSize() const
{
    return m_impl ? m_impl->canvasSize() : QSize();
}

QString Live2DModel::modelName() const
{
    return m_impl ? m_impl->modelName() : QString();
}

void Live2DModel::update(float deltaTimeSeconds)
{
    if (m_impl) {
        m_impl->updateModel(deltaTimeSeconds);
    }
}

void Live2DModel::draw()
{
    if (m_impl) {
        m_impl->drawModel();
    }
}

bool Live2DModel::playMotion(const QString &group, int index, int priority)
{
    return m_impl ? m_impl->playMotion(group, index, priority) : false;
}

QStringList Live2DModel::motionGroups() const
{
    return m_impl ? m_impl->motionGroups() : QStringList();
}

QStringList Live2DModel::expressions() const
{
    return m_impl ? m_impl->expressionNames() : QStringList();
}

bool Live2DModel::setExpression(const QString &name)
{
    return m_impl ? m_impl->setExpression(name) : false;
}

void Live2DModel::setRandomExpression()
{
    if (m_impl) {
        m_impl->setRandomExpression();
    }
}

void Live2DModel::setLookAt(float x, float y)
{
    if (m_impl) {
        m_impl->setLookAt(x, y);
    }
}

void Live2DModel::setParameter(const QString &id, float value, float weight)
{
    if (m_impl) {
        m_impl->setParameter(id, value, weight);
    }
}

float Live2DModel::parameter(const QString &id) const
{
    return m_impl ? m_impl->parameter(id) : 0.0f;
}

void Live2DModel::resetParameters()
{
    if (m_impl) {
        m_impl->resetParameters();
    }
}

void Live2DModel::setLipSync(float value)
{
    if (m_impl) {
        m_impl->setLipSync(value);
    }
}
