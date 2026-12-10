// Live2D Cubism 模型封装。参考官方 OpenGL 示例（LAppModel）的加载/更新流程，
// 但只保留客户端需要的最小实现。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

// glew.h 必须先于任何会引入 GL/gl.h 的头文件（包括 Qt 的 QOpenGLContext）。
#include <GL/glew.h>

#include "live2d_engine.h"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QOpenGLContext>
#include <QPair>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QStringList>
#include <QVector>
#include <QtDebug>

#include "../crash_handler.h"

#include <cstdlib>
#include <cstring>
#include <string>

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

void live2dTrace(const QString &message);

void live2dLog(const Csm::csmChar *message)
{
    // 以前只丢进 qWarning，GUI 程序看不到；现在写进 live2d.log，
    // 着色器编译失败之类的问题才能被看见。
    live2dTrace(QStringLiteral("CSM: %1")
                    .arg(QString::fromUtf8(message ? message : "").trimmed()));
}

/// 框架全局只需启动一次，进程退出时统一释放。
bool ensureFramework(QString *error)
{
    static bool ready = false;
    if (ready) {
        return true;
    }
    static CubismAllocator allocator;
    // 关键：CubismFramework::StartUp 内部只保存 Option 的**指针**
    // （CubismFramework.cpp: const Option* s_option; s_option = option;），
    // 传局部变量会在本函数返回后悬垂，表现为时好时坏的
    // "File loader is not set."，导致着色器只加载一部分、绘制全空。
    // 所以必须是静态对象，生命周期覆盖整个进程。
    static Csm::CubismFramework::Option option;
    option.LogFunction = live2dLog;
    option.LoggingLevel = Csm::CubismFramework::Option::LogLevel_Verbose;
    // 关键：Cubism 的 OpenGL 渲染器在运行时用这两个回调从磁盘读着色器
    // （FrameworkShaders/*.vert|frag）。留空会得到
    // "[CSM][E]File loader is not set."，着色器编不出来，
    // 绘制时报 GL_INVALID_OPERATION(0x502)，屏幕上什么都没有。
    option.LoadFileFunction = [](const std::string filePath,
                                 Csm::csmSizeInt *size) -> Csm::csmByte * {
        const QString fileName = QString::fromStdString(filePath);
        QFile file(fileName);
        if (!file.open(QIODevice::ReadOnly)) {
            if (size) {
                *size = 0;
            }
            live2dTrace(QStringLiteral("Cubism 读文件失败：%1").arg(fileName));
            return nullptr;
        }
        const QByteArray data = file.readAll();
        if (size) {
            *size = static_cast<Csm::csmSizeInt>(data.size());
        }
        auto *buffer = static_cast<Csm::csmByte *>(malloc(static_cast<size_t>(data.size())));
        if (!buffer) {
            if (size) {
                *size = 0;
            }
            return nullptr;
        }
        memcpy(buffer, data.constData(), static_cast<size_t>(data.size()));
        return buffer;
    };
    option.ReleaseBytesFunction = [](Csm::csmByte *bytes) { free(bytes); };
    if (!Csm::CubismFramework::StartUp(&allocator, &option)) {
        if (error) {
            *error = QStringLiteral("Live2D 框架初始化失败");
        }
        return false;
    }
    // 运行期自检：着色器要靠这个回调从磁盘读，为空就一定会
    // 报 "[CSM][E]File loader is not set." 并导致画面全空。
    const auto loader = Csm::CubismFramework::GetLoadFileFunction();
    live2dTrace(QStringLiteral("Cubism 文件加载器：%1 (0x%2)")
                    .arg(loader ? QStringLiteral("已就绪") : QStringLiteral("为空"))
                    .arg(reinterpret_cast<quintptr>(loader), 0, 16));
    Csm::CubismFramework::Initialize();
    ready = true;
    return true;
}

/// 把字符串外的科学计数法展开成普通小数。
/// SDK 的数字解析器只认数字、`-`、`.`，遇到 `e`/`E` 直接报错。
QByteArray expandExponents(const QByteArray &json)
{
    QByteArray out;
    out.reserve(json.size());
    const int n = json.size();
    bool inString = false;
    bool escaped = false;
    for (int i = 0; i < n;) {
        const char c = json.at(i);
        if (inString) {
            out.append(c);
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                inString = false;
            }
            ++i;
            continue;
        }
        if (c == '"') {
            inString = true;
            out.append(c);
            ++i;
            continue;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            int j = i;
            bool hasExp = false;
            while (j < n) {
                const char d = json.at(j);
                if ((d >= '0' && d <= '9') || d == '.' || d == '-' || d == '+') {
                    ++j;
                    continue;
                }
                if (d == 'e' || d == 'E') {
                    hasExp = true;
                    ++j;
                    continue;
                }
                break;
            }
            const QByteArray token = json.mid(i, j - i);
            bool ok = false;
            const double value = token.toDouble(&ok);
            if (hasExp && ok) {
                QString text = QString::number(value, 'f', 10);
                while (text.contains(QLatin1Char('.')) && text.endsWith(QLatin1Char('0'))) {
                    text.chop(1);
                }
                if (text.endsWith(QLatin1Char('.'))) {
                    text.chop(1);
                }
                out.append(text.toLatin1());
            } else {
                out.append(token);
            }
            i = j;
            continue;
        }
        out.append(c);
        ++i;
    }
    return out;
}

/// 交给 SDK 之前把 model3.json 规范化。
///
/// Cubism 自带的 JSON 解析器有两处硬限制（CubismJson.cpp）：
///   1. 字符串不支持 `\uXXXX` 转义（直接 _error）
///   2. 数字只认 `\n` 或 `,` 作为结束符，紧凑写法 `"CenterY":5.5}` 会报
///      "non-numeric charactor found"，也不支持 `1e-5`
/// 解析失败后 CubismModelSettingJson 的 _jsonValue 是空的，
/// 后续任何 GetXxx() 都会解引用空指针崩溃（实测 IsExistModelFile 第 85 行）。
/// 这里用 Qt 解析并重新按缩进序列化：转义被解开、每个数字后面都是换行。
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

/// 把任意 SDK 要解析的 JSON 规范化（动作、表情、物理、姿势都走同一套解析器）。
QByteArray normalizeSdkJson(const QByteArray &raw)
{
    if (raw.isEmpty()) {
        return raw;
    }
    QJsonParseError err {};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return raw;   // 不是对象就原样交给 SDK
    }
    return expandExponents(doc.toJson(QJsonDocument::Indented));
}

QByteArray readSdkJson(const QString &path)
{
    return normalizeSdkJson(readFile(path, nullptr));
}

Csm::CubismIdHandle idOf(const char *name)
{
    return Csm::CubismFramework::GetIdManager()->GetId(name);
}

/// 逐阶段写日志：Live2D 崩溃多半是访问冲突，没有异常可抓，
/// 有了这个文件至少能知道挂在「加载模型 / 建纹理 / 首帧绘制」哪一步。
void live2dTrace(const QString &message)
{
    QDir().mkpath(crashLogDir());
    QFile file(QDir(crashLogDir()).filePath(QStringLiteral("live2d.log")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        return;
    }
    file.write(QStringLiteral("[%1] %2\n")
                   .arg(QDateTime::currentDateTime().toString(Qt::ISODate), message)
                   .toUtf8());
}

/// 在模型目录里解析声明过的文件。
/// model3.json 里的路径大小写、子目录位置常常和实际解压结果对不上，
/// 直接拼路径会读不到文件，缺纹理时渲染阶段就会越界崩溃。
QString resolveModelFile(const QString &homeDir, const QString &declared)
{
    if (declared.isEmpty()) {
        return QString();
    }
    const QDir home(homeDir);
    const QString direct = home.filePath(declared);
    if (QFileInfo::exists(direct)) {
        return direct;
    }

    const QString fileName = QFileInfo(declared).fileName();
    const QFileInfoList subdirs =
        home.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &subdir : subdirs) {
        const QString candidate = QDir(subdir.absoluteFilePath()).filePath(fileName);
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }

    const QFileInfoList files = home.entryInfoList(QDir::Files, QDir::Name);
    for (const QFileInfo &file : files) {
        if (file.fileName().compare(fileName, Qt::CaseInsensitive) == 0) {
            return file.absoluteFilePath();
        }
    }
    for (const QFileInfo &subdir : subdirs) {
        const QFileInfoList nested =
            QDir(subdir.absoluteFilePath()).entryInfoList(QDir::Files, QDir::Name);
        for (const QFileInfo &file : nested) {
            if (file.fileName().compare(fileName, Qt::CaseInsensitive) == 0) {
                return file.absoluteFilePath();
            }
        }
    }
    return QString();
}

} // namespace

void live2dTraceLog(const QString &message)
{
    live2dTrace(message);
}

QString live2dValidatePackage(const QString &modelJsonPath)
{
    QFile file(modelJsonPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return QStringLiteral("无法读取 model3.json");
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (document.isNull()) {
        return QStringLiteral("model3.json 解析失败");
    }
    const QString home = QFileInfo(modelJsonPath).absolutePath();
    const QJsonObject references =
        document.object().value(QStringLiteral("FileReferences")).toObject();

    const QString model = references.value(QStringLiteral("Moc")).toString();
    if (model.isEmpty()) {
        return QStringLiteral("model3.json 缺少 Moc 字段");
    }
    if (resolveModelFile(home, model).isEmpty()) {
        return QStringLiteral("缺少模型文件：%1").arg(model);
    }

    const QJsonArray textures = references.value(QStringLiteral("Textures")).toArray();
    if (textures.isEmpty()) {
        return QStringLiteral("model3.json 没有声明纹理");
    }
    QStringList missing;
    for (const QJsonValue &value : textures) {
        const QString name = value.toString();
        if (name.isEmpty() || resolveModelFile(home, name).isEmpty()) {
            missing.append(name.isEmpty() ? QStringLiteral("(空名)") : name);
        }
    }
    if (!missing.isEmpty()) {
        return QStringLiteral("模型缺少纹理：%1（模型包可能不完整）")
            .arg(missing.mid(0, 4).join(QStringLiteral("、")));
    }
    return QString();
}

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
    /// 诊断用：模型可绘制网格数，-1 表示模型没加载。
    int drawableCount() const;
    int textureCount() const { return m_textureCount; }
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
    /// 模型声明的纹理数量：实际加载数少于它时禁止绘制，避免渲染器越界。
    int m_textureCount = 0;
    float m_lipSync = -1.0f;
    Csm::CubismIdHandle m_idAngleX = nullptr;
    Csm::CubismIdHandle m_idAngleY = nullptr;
    Csm::CubismIdHandle m_idAngleZ = nullptr;
    Csm::CubismIdHandle m_idBodyAngleX = nullptr;
    Csm::CubismIdHandle m_idEyeBallX = nullptr;
    Csm::CubismIdHandle m_idEyeBallY = nullptr;
    Csm::CubismIdHandle m_idBreath = nullptr;
};

bool Live2DModelImpl::load(const QString &jsonPath, int width, int height, QString *error)
{
    live2dTrace(QStringLiteral("开始加载模型：%1 (%2x%3)").arg(jsonPath).arg(width).arg(height));
    if (!ensureFramework(error)) {
        live2dTrace(QStringLiteral("框架初始化失败：%1").arg(error ? *error : QString()));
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

    // 先自己验一遍，再规范化成 SDK 能吃的样子（见 normalize 注释）。
    // 不这么做的话，紧凑 JSON 里的 `5.5}` 会让 SDK 解析失败，
    // 随后 IsExistModelFile() 解引用空指针直接崩。
    QJsonParseError jsonError {};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &jsonError);
    const QJsonObject refs = doc.object().value(QStringLiteral("FileReferences")).toObject();
    if (jsonError.error != QJsonParseError::NoError
        || refs.value(QStringLiteral("Moc")).toString().isEmpty()) {
        if (error) {
            *error = QStringLiteral("模型描述文件无效（不是有效的 model3.json）：%1")
                         .arg(jsonError.error != QJsonParseError::NoError
                                  ? jsonError.errorString()
                                  : QStringLiteral("缺少 FileReferences.Moc"));
        }
        live2dTrace(QStringLiteral("模型描述校验失败：%1").arg(error ? *error : QString()));
        return false;
    }
    // 缩进序列化：数字后面一定是换行，SDK 的数字解析器才肯收尾
    QByteArray sdkJson = doc.toJson(QJsonDocument::Indented);
    sdkJson = expandExponents(sdkJson);
    if (sdkJson.isEmpty()) {
        if (error) {
            *error = QStringLiteral("模型描述文件为空");
        }
        return false;
    }

    m_setting = new Csm::CubismModelSettingJson(
        reinterpret_cast<const Csm::csmByte *>(sdkJson.constData()),
        static_cast<Csm::csmSizeInt>(sdkJson.size()));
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
    while (glGetError() != GL_NO_ERROR) {
    }
    CreateRenderer(static_cast<Csm::csmUint32>(m_width),
                   static_cast<Csm::csmUint32>(m_height));
    live2dTrace(QStringLiteral("创建渲染器 %1x%2 glError=0x%3")
                    .arg(m_width)
                    .arg(m_height)
                    .arg(glGetError(), 0, 16));
    if (!setupTextures(error)) {
        live2dTrace(QStringLiteral("纹理阶段失败：%1").arg(error ? *error : QString()));
        return false;
    }
    // 混合模式（5.3+）要按渲染目标尺寸建离屏缓冲；模型加载完再显式设一次，
    // 避免渲染器拿到 0x0 的离屏目标导致混合着色器采样到空纹理。
    if (auto *renderer = GetRenderer<Csm::Rendering::CubismRenderer_OpenGLES2>()) {
        renderer->SetRenderTargetSize(static_cast<Csm::csmUint32>(m_width),
                                      static_cast<Csm::csmUint32>(m_height));
    }
    live2dTrace(QStringLiteral("模型加载完成（渲染目标 %1x%2）").arg(m_width).arg(m_height));
    return true;
}

void Live2DModelImpl::setupModel(Csm::ICubismModelSetting *setting)
{
    _updating = true;
    _initialized = false;

    QString path;

    // ---- moc3 ----
    if (strcmp(setting->GetModelFileName(), "") != 0) {
        const QString declared = QString::fromUtf8(setting->GetModelFileName());
        path = resolveModelFile(m_homeDir, declared);
        live2dTrace(QStringLiteral("moc3: %1 → %2")
                        .arg(declared, path.isEmpty() ? QStringLiteral("(缺失)") : path));
        const QByteArray buffer = path.isEmpty() ? QByteArray() : readFile(path, nullptr);
        if (!buffer.isEmpty()) {
            LoadModel(reinterpret_cast<const Csm::csmByte *>(buffer.constData()),
                      static_cast<Csm::csmSizeInt>(buffer.size()));
        }
    }
    if (!GetModel()) {
        live2dTrace(QStringLiteral("moc3 加载失败，放弃该模型"));
        return;
    }

    // ---- 表情 ----
    const int expressionCount = setting->GetExpressionCount();
    for (int i = 0; i < expressionCount; ++i) {
        const QString name = QString::fromUtf8(setting->GetExpressionName(i));
        const QString file =
            resolveModelFile(m_homeDir, QString::fromUtf8(setting->GetExpressionFileName(i)));
        const QByteArray buffer = readSdkJson(file);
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
        path = resolveModelFile(m_homeDir, QString::fromUtf8(setting->GetPhysicsFileName()));
        const QByteArray buffer = readSdkJson(path);
        if (!buffer.isEmpty()) {
            LoadPhysics(reinterpret_cast<const Csm::csmByte *>(buffer.constData()),
                        static_cast<Csm::csmSizeInt>(buffer.size()));
        }
    }

    // ---- 姿势 ----
    if (strcmp(setting->GetPoseFileName(), "") != 0) {
        path = resolveModelFile(m_homeDir, QString::fromUtf8(setting->GetPoseFileName()));
        const QByteArray buffer = readSdkJson(path);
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
        path = resolveModelFile(m_homeDir, QString::fromUtf8(setting->GetUserDataFile()));
        const QByteArray buffer = readSdkJson(path);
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
        const QString file = resolveModelFile(
            m_homeDir,
            QString::fromUtf8(m_setting->GetMotionFileName(group.toStdString().c_str(), i)));
        const QByteArray buffer = readSdkJson(file);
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
    // 与上面的预乘贴图一致；混合模式模型必须如此。
    renderer->IsPremultipliedAlpha(true);

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    const int textureCount = m_setting->GetTextureCount();
    live2dTrace(QStringLiteral("纹理声明数：%1").arg(textureCount));
    if (textureCount <= 0) {
        if (error) {
            *error = QStringLiteral("模型没有声明任何纹理");
        }
        return false;
    }

    QStringList missing;
    for (int i = 0; i < textureCount; ++i) {
        const char *name = m_setting->GetTextureFileName(i);
        if (!name || strcmp(name, "") == 0) {
            missing.append(QStringLiteral("#%1(未声明)").arg(i));
            continue;
        }
        const QString declared = QString::fromUtf8(name);
        const QString path = resolveModelFile(m_homeDir, declared);
        QImage image;
        if (!path.isEmpty()) {
            image = QImage(path);
        }
        if (image.isNull()) {
            missing.append(declared);
            live2dTrace(QStringLiteral("纹理缺失：%1").arg(declared));
            continue;
        }
        // 5.3+ 的混合模式模型必须走预乘 Alpha：SDK 在
        // SetupShaderProgramForDrawable 里只有 isPremultipliedAlpha 为真时
        // 才给 baseColor.R/G/B 赋值，否则是未初始化的栈垃圾（常为 0 → 纯黑）。
        image = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);

        GLuint texture = 0;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        // 上传前先记一个源像素：源图是彩色还是本来就是黑的，一眼可辨。
        const QRgb srcPixel = image.pixel(image.width() / 2, image.height() / 2);
        live2dTrace(QStringLiteral("贴图源[%1] 中心 rgba(%2,%3,%4,%5) 尺寸 %6x%7")
                        .arg(i)
                        .arg(qRed(srcPixel))
                        .arg(qGreen(srcPixel))
                        .arg(qBlue(srcPixel))
                        .arg(qAlpha(srcPixel))
                        .arg(image.width())
                        .arg(image.height()));

        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, image.width(), image.height(), 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, image.constBits());
        // 必须生成 mipmap：SDK 的 CubismShader_OpenGLES2::SetupTexture 每次绘制都会把
        // GL_TEXTURE_MIN_FILTER 设成 GL_LINEAR_MIPMAP_LINEAR。没有 mipmap 链的纹理
        // 在 mipmap 过滤下是「不完整纹理」，采样一律返回 (0,0,0,1) —— 正是纯黑带 Alpha。
        glGenerateMipmap(GL_TEXTURE_2D);
        m_textures.append(texture);
        renderer->BindTexture(static_cast<Csm::csmUint32>(i), texture);

        // 再问 GPU：这张贴图到底有没有按预期建出来。
        GLint texW = 0;
        GLint texH = 0;
        GLint texFmt = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &texW);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &texH);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &texFmt);
        live2dTrace(QStringLiteral("贴图 GPU[%1] id=%2 %3x%4 fmt=0x%5 isTexture=%6 glError=0x%7")
                        .arg(i)
                        .arg(texture)
                        .arg(texW)
                        .arg(texH)
                        .arg(texFmt, 0, 16)
                        .arg(glIsTexture(texture) ? 1 : 0)
                        .arg(glGetError(), 0, 16));
    }

    if (!missing.isEmpty()) {
        // 缺纹理时渲染器会按下标取纹理，越界就是访问冲突（表现为「召唤即崩溃」）。
        // 宁可不加载，也不能带着不完整的纹理去画。
        if (error) {
            *error = QStringLiteral("模型缺少纹理文件（%1），请确认模型包完整")
                         .arg(missing.mid(0, 4).join(QStringLiteral("、")));
        }
        return false;
    }
    m_textureCount = textureCount;
    live2dTrace(QStringLiteral("纹理加载完成：%1 张，glError=0x%2")
                    .arg(m_textures.size())
                    .arg(glGetError(), 0, 16));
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

    // 没有当前上下文时调 glDeleteTextures 可能直接崩在驱动里，直接放弃这些 GL 对象。
    if (QOpenGLContext::currentContext()) {
        for (GLuint texture : m_textures) {
            glDeleteTextures(1, &texture);
        }
    }
    m_textures.clear();
    m_textureCount = 0;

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
    if (!GetModel() || !_motionManager) {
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
    // 纹理不齐就不画：渲染器按 index 取纹理，缺一张就会越界。
    if (m_textures.size() < m_textureCount) {
        return;
    }
    auto *renderer = GetRenderer<Csm::Rendering::CubismRenderer_OpenGLES2>();
    if (!renderer) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            live2dTrace(QStringLiteral("drawModel：渲染器为空（类型转换失败）"));
        }
        return;
    }

    // 与官方 LAppModel::Draw 一致：竖屏时先把模型宽度归一到 2.0，再按宽高比缩放。
    Csm::CubismMatrix44 projection;
    if (GetModel()->GetCanvasWidth() > 1.0f && m_width < m_height) {
        _modelMatrix->SetWidth(2.0f);
        projection.Scale(1.0f, static_cast<float>(m_width) / static_cast<float>(m_height));
    } else {
        projection.Scale(static_cast<float>(m_height) / static_cast<float>(m_width), 1.0f);
    }
    projection.MultiplyByMatrix(_modelMatrix);
    renderer->SetMvpMatrix(&projection);

    static bool traceOnce = true;
    if (traceOnce) {
        while (glGetError() != GL_NO_ERROR) {
        }
        live2dTrace(QStringLiteral("drawModel：开始 DrawModel（drawable=%1，投影前 %2x%3）")
                        .arg(GetModel()->GetDrawableCount())
                        .arg(m_width)
                        .arg(m_height));
        renderer->DrawModel();
        live2dTrace(QStringLiteral("drawModel：DrawModel 结束，glError=0x%1")
                        .arg(glGetError(), 0, 16));
        traceOnce = false;
        return;
    }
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
    if (!_motionManager) {
        return false;
    }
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

int Live2DModelImpl::drawableCount() const
{
    if (!GetModel()) {
        return -1;
    }
    return static_cast<int>(GetModel()->GetDrawableCount());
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
    // 关键顺序：CubismUserModel 的构造函数里就会用 SDK 分配器
    // （CubismMotionManager / ExpressionManager / DragManager 都在构造函数里 new），
    // 所以必须先把框架 StartUp + Initialize 起来，否则分配器是空指针，
    // 构造函数里第一次 Allocate 就会访问冲突——表现为「召唤即崩」。
    QString message;
    if (!ensureFramework(&message)) {
        if (error) {
            *error = message.isEmpty() ? QStringLiteral("Live2D 框架初始化失败") : message;
        }
        live2dTrace(QStringLiteral("框架未就绪，拒绝构造模型：%1").arg(message));
        return false;
    }

    release();
    auto *impl = new Live2DModelImpl();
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

int Live2DModel::drawableCount() const
{
    return m_impl ? m_impl->drawableCount() : -1;
}

int Live2DModel::textureCount() const
{
    return m_impl ? m_impl->textureCount() : 0;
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
