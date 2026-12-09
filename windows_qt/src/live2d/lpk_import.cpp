#include "lpk_import.h"

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>

namespace LpkImport {

namespace {

const char *kManifestName = "1d862f7d02e6008f4550188a31ca654f";

void appendLog(QString *log, const QString &line)
{
    if (!log) {
        return;
    }
    log->append(line);
    log->append(QLatin1Char('\n'));
    qInfo().noquote() << "[lpk]" << line;
}

quint32 makeKeyImpl(const QString &text)
{
    quint32 ret = 0;
    for (const QChar ch : text) {
        ret = ret * 31u + static_cast<quint32>(ch.unicode());
    }
    return ret;
}

QByteArray decryptImpl(const QByteArray &data, quint32 key)
{
    QByteArray out;
    out.resize(data.size());
    const auto *src = reinterpret_cast<const uchar *>(data.constData());
    auto *dst = reinterpret_cast<uchar *>(out.data());
    const qint32 startKey = static_cast<qint32>(key);
    for (int offset = 0; offset < data.size(); offset += 1024) {
        const int end = qMin(offset + 1024, data.size());
        qint32 k = startKey;
        for (int i = offset; i < end; ++i) {
            // 与 Rust 版一致：先算 2531011 + 214013*k，再算术右移 16 位取低 16 位
            const qint64 mixed = 2531011LL + 214013LL * static_cast<qint64>(k);
            k = static_cast<qint32>((mixed >> 16) & 0xFFFF);
            dst[i] = static_cast<uchar>((k & 0xFF) ^ src[i]);
        }
    }
    return out;
}

/// 按内容判断真实扩展名（解密后没有名字信息）。
QString sniffExtension(const QByteArray &data, QString *subKind = nullptr)
{
    if (subKind) {
        subKind->clear();
    }
    const int n = data.size();
    const auto byteAt = [&data](int i) {
        return static_cast<uchar>(data.at(i));
    };
    if (n >= 4 && data.startsWith("MOC3")) {
        return QStringLiteral(".moc3");
    }
    static const uchar png[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (n >= 8) {
        bool isPng = true;
        for (int i = 0; i < 8; ++i) {
            if (byteAt(i) != png[i]) {
                isPng = false;
                break;
            }
        }
        if (isPng) {
            return QStringLiteral(".png");
        }
    }
    if (n >= 3 && byteAt(0) == 0xFF && byteAt(1) == 0xD8 && byteAt(2) == 0xFF) {
        return QStringLiteral(".jpg");
    }
    if (n >= 4 && data.startsWith("RIFF")) {
        return QStringLiteral(".wav");
    }
    if (n >= 4 && data.startsWith("OggS")) {
        return QStringLiteral(".ogg");
    }
    if (n >= 3 && data.startsWith("ID3")) {
        return QStringLiteral(".mp3");
    }
    if (n > 0 && (byteAt(0) == '{' || byteAt(0) == '[')) {
        QJsonParseError err {};
        const QJsonDocument doc = QJsonDocument::fromJson(data, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            return QStringLiteral(".json");
        }
        const QJsonObject obj = doc.object();
        if (obj.contains(QStringLiteral("FileReferences"))) {
            // 控制器/物理配置也带 FileReferences（且为空），
            // 只有 Moc 非空才是模型描述文件。
            const QJsonObject refs = obj.value(QStringLiteral("FileReferences")).toObject();
            if (!refs.value(QStringLiteral("Moc")).toString().isEmpty()) {
                return QStringLiteral(".model3.json");
            }
            return QStringLiteral(".json");
        }
        if (obj.contains(QStringLiteral("Curves")) && obj.contains(QStringLiteral("Meta"))) {
            return QStringLiteral(".motion3.json");
        }
        if (obj.value(QStringLiteral("Type")).toString() == QStringLiteral("Live2D Expression")) {
            return QStringLiteral(".exp3.json");
        }
        if (obj.contains(QStringLiteral("Parameters")) && obj.contains(QStringLiteral("Meta"))) {
            return QStringLiteral(".exp3.json");
        }
        if (obj.contains(QStringLiteral("PhysicsSettings"))) {
            return QStringLiteral(".physics3.json");
        }
        if (obj.contains(QStringLiteral("Transforms"))) {
            return QStringLiteral(".pose3.json");
        }
        return QStringLiteral(".json");
    }
    return {};
}

bool readFileBytes(const QString &path, QByteArray *out)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    *out = file.readAll();
    return true;
}

bool writeFileBytes(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(data) == data.size();
}

/// 用系统 tar（bsdtar）解 zip；Windows 10 1803+ 自带。
bool extractZip(const QString &lpkPath, const QString &destDir, QString *error)
{
    QProcess proc;
    proc.setWorkingDirectory(destDir);
    proc.start(QStringLiteral("tar"),
               {QStringLiteral("-xf"), QDir::toNativeSeparators(lpkPath),
                QStringLiteral("-C"), QDir::toNativeSeparators(destDir)});
    if (!proc.waitForFinished(120000)) {
        proc.kill();
        if (error) {
            *error = QStringLiteral("解包超时");
        }
        return false;
    }
    if (proc.exitCode() != 0) {
        if (error) {
            *error = QStringLiteral("解包失败：")
                + QString::fromLocal8Bit(proc.readAllStandardError()).trimmed();
        }
        return false;
    }
    return true;
}

QJsonObject readManifest(const QString &dir, QString *error)
{
    const QStringList candidates = {
        QDir(dir).filePath(QString::fromLatin1(kManifestName)),
        QDir(dir).filePath(QStringLiteral("config.mlve")),
    };
    for (const QString &path : candidates) {
        QByteArray raw;
        if (!readFileBytes(path, &raw)) {
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(raw);
        if (doc.isObject()) {
            return doc.object();
        }
    }
    // 兜底：任意明文 JSON 条目
    QDirIterator it(dir, QDir::Files);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.endsWith(QStringLiteral(".bin3")) || path.endsWith(QStringLiteral(".bin"))) {
            continue;
        }
        QByteArray raw;
        if (!readFileBytes(path, &raw) || raw.isEmpty() || raw.at(0) != '{') {
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(raw);
        if (doc.isObject() && doc.object().contains(QStringLiteral("list"))) {
            return doc.object();
        }
    }
    if (error) {
        *error = QStringLiteral("读不到 Live2DViewerEX 清单（不是标准 .lpk）");
    }
    return {};
}

QString stripModelSuffix(QString name)
{
    const QStringList suffixes = {QStringLiteral(".model3.json"), QStringLiteral(".model3"),
                                  QStringLiteral(".json")};
    for (const QString &suffix : suffixes) {
        if (name.endsWith(suffix, Qt::CaseInsensitive)) {
            name.chop(suffix.size());
            break;
        }
    }
    return name.trimmed();
}

} // namespace

quint32 makeKey(const QString &text)
{
    return makeKeyImpl(text);
}

QByteArray decryptEntry(const QByteArray &data, quint32 key)
{
    return decryptImpl(data, key);
}

Result importTo(const QString &lpkPath, const QString &targetRoot, const QString &name,
                bool overwrite)
{
    Result result;
    if (!QFileInfo::exists(lpkPath)) {
        result.error = QStringLiteral("文件不存在：") + lpkPath;
        return result;
    }

    QTemporaryDir temp;
    if (!temp.isValid()) {
        result.error = QStringLiteral("无法创建临时目录");
        return result;
    }
    QString error;
    if (!extractZip(lpkPath, temp.path(), &error)) {
        result.error = error;
        return result;
    }
    appendLog(&result.log, QStringLiteral("已解包到临时目录"));

    const QJsonObject manifest = readManifest(temp.path(), &error);
    if (manifest.isEmpty()) {
        result.error = error;
        return result;
    }
    const QString lpkType = manifest.value(QStringLiteral("type")).toString();
    const QString pkgId = manifest.value(QStringLiteral("id")).toString();
    const QString encrypt = manifest.value(QStringLiteral("encrypt")).toString();
    appendLog(&result.log, QStringLiteral("清单：type=%1 id=%2 encrypt=%3")
                               .arg(lpkType, pkgId, encrypt));

    // 模型条目与名字（costume 里第一个 path）
    QStringList modelEntries;
    QString modelName;
    for (const QJsonValue &charaValue : manifest.value(QStringLiteral("list")).toArray()) {
        const QJsonObject chara = charaValue.toObject();
        const QString charName = chara.value(QStringLiteral("character")).toString();
        const QJsonArray costumes = chara.value(QStringLiteral("costume")).toArray();
        for (int i = 0; i < costumes.size(); ++i) {
            const QJsonObject costume = costumes.at(i).toObject();
            const QString path = costume.value(QStringLiteral("path")).toString();
            if (path.isEmpty()) {
                continue;
            }
            modelEntries.append(path);
            if (modelName.isEmpty()) {
                modelName = stripModelSuffix(costume.value(QStringLiteral("name")).toString());
                if (modelName.isEmpty()) {
                    modelName = charName.isEmpty()
                        ? QStringLiteral("character_%1").arg(i)
                        : QStringLiteral("%1_%2").arg(charName).arg(i);
                }
            }
        }
    }
    if (modelEntries.isEmpty()) {
        result.error = QStringLiteral("包里没有 model3.json 条目");
        return result;
    }

    // Steam 工坊包的密钥还要 config.json
    QString wsFileId;
    QString wsMetaData;
    const bool needsWorkshop = lpkType == QStringLiteral("STM_1_0")
        && encrypt != QStringLiteral("false");
    if (needsWorkshop) {
        const QString cfgPath = QFileInfo(lpkPath).dir().filePath(QStringLiteral("config.json"));
        QByteArray raw;
        if (!readFileBytes(cfgPath, &raw)) {
            result.error = QStringLiteral(
                "这是 Steam 工坊加密包（STM_1_0），需要与 .lpk 同目录的 config.json");
            return result;
        }
        const QJsonObject cfg = QJsonDocument::fromJson(raw).object();
        // 工坊 config.json 用的是驼峰字段（fileId / metaData），
        // 兼容写成下划线的老包。
        wsFileId = cfg.value(QStringLiteral("fileId")).toString();
        if (wsFileId.isEmpty()) {
            wsFileId = cfg.value(QStringLiteral("file_id")).toString();
        }
        wsMetaData = cfg.value(QStringLiteral("metaData")).toString();
        if (wsMetaData.isEmpty()) {
            wsMetaData = cfg.value(QStringLiteral("meta_data")).toString();
        }
        appendLog(&result.log, QStringLiteral("工坊 config：file_id=%1").arg(wsFileId));
    }

    const bool encrypted = encrypt != QStringLiteral("false");
    const auto keyFor = [&](const QString &entryName) -> quint32 {
        if (lpkType == QStringLiteral("STD_1_0") || lpkType == QStringLiteral("STD2_0")) {
            return makeKeyImpl(pkgId + entryName);
        }
        if (lpkType == QStringLiteral("STM_1_0")) {
            if (!encrypted) {
                return 0;
            }
            return makeKeyImpl(pkgId + wsFileId + entryName + wsMetaData);
        }
        return makeKeyImpl(pkgId + entryName);
    };

    // 逐条解密 + 按内容改名
    QStringList files;
    QDirIterator it(temp.path(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        files.append(it.next());
    }
    QHash<QString, QString> renameMap;   // 旧名（不含目录）→ 新名
    QHash<QString, QString> modelJsonTexts;
    int decrypted = 0;
    for (const QString &path : files) {
        const QString fileName = QFileInfo(path).fileName();
        if (fileName == QString::fromLatin1(kManifestName)
            || fileName == QStringLiteral("config.mlve")) {
            continue;
        }
        QByteArray raw;
        if (!readFileBytes(path, &raw)) {
            continue;
        }
        QByteArray data = raw;
        if (encrypted) {
            data = decryptImpl(raw, keyFor(fileName));
            ++decrypted;
        }
        QString newName;
        if (modelEntries.contains(fileName)) {
            newName = (name.isEmpty() ? modelName : name) + QStringLiteral(".model3.json");
            modelJsonTexts.insert(fileName, QString::fromUtf8(data));
        } else {
            const QString ext = sniffExtension(data);
            if (!ext.isEmpty()) {
                newName = QFileInfo(fileName).completeBaseName() + ext;
            }
        }
        if (newName.isEmpty() || newName == fileName) {
            writeFileBytes(path, data);
            continue;
        }
        renameMap.insert(fileName, newName);
        writeFileBytes(QDir(QFileInfo(path).absolutePath()).filePath(newName), data);
        QFile::remove(path);
    }
    appendLog(&result.log, QStringLiteral("解密条目 %1 个，改名 %2 个")
                               .arg(decrypted)
                               .arg(renameMap.size()));
    if (modelJsonTexts.isEmpty()) {
        result.error = QStringLiteral("包里没有找到 model3.json 条目");
        return result;
    }

    // 改写 model3.json 里的哈希引用
    for (auto it2 = modelJsonTexts.begin(); it2 != modelJsonTexts.end(); ++it2) {
        QString text = it2.value();
        for (auto r = renameMap.constBegin(); r != renameMap.constEnd(); ++r) {
            text.replace(r.key(), r.value());
        }
        const QString outName = renameMap.value(it2.key(),
                                               (name.isEmpty() ? modelName : name)
                                                   + QStringLiteral(".model3.json"));
        writeFileBytes(QDir(temp.path()).filePath(outName), text.toUtf8());
        QFile::remove(QDir(temp.path()).filePath(it2.key()));
    }

    // 找到模型目录（model3.json 所在层），搬到目标位置
    QString modelDirInTemp;
    {
        QDirIterator scan(temp.path(), {QStringLiteral("*.model3.json")}, QDir::Files,
                          QDirIterator::Subdirectories);
        if (scan.hasNext()) {
            modelDirInTemp = QFileInfo(scan.next()).absolutePath();
        }
    }
    if (modelDirInTemp.isEmpty()) {
        result.error = QStringLiteral("解密后没有找到 model3.json");
        return result;
    }

    const QString finalName = name.isEmpty() ? modelName : name;
    const QString target = QDir(targetRoot).filePath(finalName);
    if (QFileInfo::exists(target)) {
        if (!overwrite) {
            result.error = QStringLiteral("目标已存在：") + target;
            return result;
        }
        QDir(target).removeRecursively();
    }
    QDir().mkpath(targetRoot);
    if (!QDir().rename(modelDirInTemp, target)) {
        // rename 跨卷会失败，退回复制
        QDir().mkpath(target);
        QDirIterator copyIt(modelDirInTemp, QDir::Files, QDirIterator::Subdirectories);
        while (copyIt.hasNext()) {
            const QString src = copyIt.next();
            const QString rel = QDir(modelDirInTemp).relativeFilePath(src);
            QFile::copy(src, QDir(target).filePath(rel));
        }
    }

    // 校验
    const QString modelJson = QDir(target).filePath(finalName + QStringLiteral(".model3.json"));
    QByteArray jsonRaw;
    if (!readFileBytes(modelJson, &jsonRaw)) {
        result.error = QStringLiteral("导入后找不到 model3.json");
        return result;
    }
    QJsonParseError modelError {};
    const QJsonObject model = QJsonDocument::fromJson(jsonRaw, &modelError).object();
    if (model.isEmpty()) {
        result.error = QStringLiteral("解密后的 model3.json 无法解析（密钥不对或包结构异常）：%1")
                           .arg(modelError.errorString());
        return result;
    }
    const QJsonObject refs = model.value(QStringLiteral("FileReferences")).toObject();
    const QString moc = refs.value(QStringLiteral("Moc")).toString();
    const QJsonArray textures = refs.value(QStringLiteral("Textures")).toArray();
    if (moc.isEmpty() || !QFileInfo::exists(QDir(target).filePath(moc))) {
        result.error = QStringLiteral("缺少模型文件：%1").arg(moc);
        return result;
    }
    for (const QJsonValue &tex : textures) {
        if (!QFileInfo::exists(QDir(target).filePath(tex.toString()))) {
            result.error = QStringLiteral("缺少纹理：%1").arg(tex.toString());
            return result;
        }
    }

    int motionCount = 0;
    const QJsonObject motions = refs.value(QStringLiteral("Motions")).toObject();
    for (auto m = motions.constBegin(); m != motions.constEnd(); ++m) {
        motionCount += m.value().toArray().size();
    }

    result.ok = true;
    result.name = finalName;
    result.modelDir = target;
    result.modelJson = modelJson;
    result.motions = motionCount;
    result.expressions = refs.value(QStringLiteral("Expressions")).toArray().size();
    result.textures = textures.size();
    appendLog(&result.log, QStringLiteral("导入完成：%1（动作 %2，表情 %3，纹理 %4）")
                               .arg(target)
                               .arg(result.motions)
                               .arg(result.expressions)
                               .arg(result.textures));
    return result;
}

} // namespace LpkImport
