#include "asset_service.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QMessageBox>
#include <QPair>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QSharedPointer>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

namespace {

constexpr qint64 kMaxAssetBytes = 20 * 1024 * 1024; // 单个素材最大 20MB
constexpr qint64 kMaxModelPackageBytes = 100 * 1024 * 1024;   // 模型包最大 100MB
constexpr qint64 kMaxModelExtractedBytes = 512 * 1024 * 1024; // 解压后最大 512MB

QStringList imageSuffixes()
{
    return {QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
            QStringLiteral("gif"), QStringLiteral("webp"), QStringLiteral("bmp"),
            QStringLiteral("ico")};
}

QStringList audioSuffixes()
{
    return {QStringLiteral("mp3"), QStringLiteral("wav"), QStringLiteral("ogg"),
            QStringLiteral("flac"), QStringLiteral("m4a"), QStringLiteral("aac")};
}

/// 广度优先收集 model3.json，短路径优先。
/// 仓库整包下载时模型可能挂在 repo/sub/models/x/x.model3.json 这种深层路径上。
QStringList findModelJsonCandidates(const QString &dir, int maxDepth)
{
    QStringList found;
    const QDir root(dir);
    if (!root.exists()) {
        return found;
    }

    QList<QPair<QString, int>> queue;
    queue.append({root.absolutePath(), 0});
    while (!queue.isEmpty()) {
        const QPair<QString, int> item = queue.takeFirst();
        const QDir current(item.first);
        const QFileInfoList files = current.entryInfoList(
            QStringList{QStringLiteral("*.model3.json")}, QDir::Files, QDir::Name);
        for (const QFileInfo &file : files) {
            found.append(file.absoluteFilePath());
        }
        if (item.second >= maxDepth) {
            continue;
        }
        const QFileInfoList subdirs =
            current.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &subdir : subdirs) {
            queue.append({subdir.absoluteFilePath(), item.second + 1});
        }
    }
    return found;
}

/// 查 model3.json；preferName 命中时优先返回路径里带这个名字的那个
/// （整仓库下载时一个包里可能有好几个模型）。
QString findModelJsonIn(const QString &dir, int maxDepth = 4,
                        const QString &preferName = QString())
{
    const QStringList candidates = findModelJsonCandidates(dir, maxDepth);
    if (candidates.isEmpty()) {
        return QString();
    }
    if (!preferName.isEmpty()) {
        const QString needle = preferName.toLower();
        for (const QString &candidate : candidates) {
            if (candidate.toLower().contains(needle)) {
                return candidate;
            }
        }
    }
    return candidates.first();
}

/// 网页常把「详情页 / GitHub blob 页」当下载地址传过来，这里换成真正的文件地址。
QString normalizeModelUrl(const QUrl &url)
{
    const QString host = url.host().toLower();
    const QStringList parts = url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);

    if ((host == QStringLiteral("github.com") || host == QStringLiteral("www.github.com"))
        && parts.size() >= 5) {
        // /owner/repo/blob/ref/path → raw.githubusercontent.com/owner/repo/ref/path
        // 但 .model3.json 本身不能当文件下载，要留给「整仓 zip」那条路。
        if (parts.at(2) == QStringLiteral("blob") || parts.at(2) == QStringLiteral("raw")) {
            if (parts.last().endsWith(QLatin1String(".model3.json"), Qt::CaseInsensitive)) {
                return url.toString();
            }
            const QString ref = parts.at(3);
            const QString filePath = parts.mid(4).join(QLatin1Char('/'));
            return QStringLiteral("https://raw.githubusercontent.com/%1/%2/%3/%4")
                .arg(parts.at(0), parts.at(1), ref, filePath);
        }
    }
    if (host == QStringLiteral("gitee.com") && parts.size() >= 5
        && parts.at(2) == QStringLiteral("blob")) {
        QUrl out = url;
        QStringList replaced = parts;
        replaced[2] = QStringLiteral("raw");
        out.setPath(QStringLiteral("/") + replaced.join(QLatin1Char('/')));
        return out.toString();
    }
    return url.toString();
}

/// 是不是「需要先去发布页里找 zip」的 GitHub 页面地址。
bool isGitHubPageUrl(const QUrl &url)
{
    const QString host = url.host().toLower();
    if (host != QStringLiteral("github.com") && host != QStringLiteral("www.github.com")) {
        return false;
    }
    const QString path = url.path();
    if (path.contains(QStringLiteral("/releases/download/"))) {
        return false; // 已经是资源直链
    }
    if (path.endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive)) {
        return false;
    }
    return true;
}

/// GitHub 仓库页 / 目录页 / 模型描述文件 → 整仓 zip 地址（codeload）。
/// Live2D 模型经常是仓库里的一个文件夹，既没有 Release 也没有 zip 资源，
/// 这时直接下整仓 zip，再把里面那个模型目录摘出来。
QString githubArchiveUrlFor(const QUrl &url)
{
    const QString host = url.host().toLower();
    if (host != QStringLiteral("github.com") && host != QStringLiteral("www.github.com")) {
        return QString();
    }
    const QStringList parts = url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.size() < 2) {
        return QString();
    }
    const QString owner = parts.at(0);
    const QString repo = parts.at(1);
    QString ref = QStringLiteral("HEAD");

    if (parts.size() > 2) {
        const QString kind = parts.at(2);
        if (kind != QStringLiteral("tree") && kind != QStringLiteral("blob")) {
            return QString(); // issues / pulls / wiki 等不按整仓处理
        }
        if (parts.size() < 4) {
            return QString();
        }
        if (kind == QStringLiteral("blob")
            && !parts.last().endsWith(QLatin1String(".model3.json"), Qt::CaseInsensitive)) {
            return QString(); // 其它单文件走 raw 直链
        }
        ref = parts.at(3);
    }
    return QStringLiteral("https://codeload.github.com/%1/%2/zip/%3").arg(owner, repo, ref);
}

/// 下载失败的排查日志，写到数据目录，方便用户直接发过来。
void appendDownloadLog(const QString &message)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    QFile file(QDir(dir).filePath(QStringLiteral("live2d-download.log")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        return;
    }
    file.write(QStringLiteral("[%1] %2\n")
                   .arg(QDateTime::currentDateTime().toString(Qt::ISODate), message)
                   .toUtf8());
}

/// 按文件头判断是不是 zip：不信任 Content-Type，很多站点会把它标成网页。
bool fileLooksLikeZip(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray head = file.read(4);
    return head.startsWith(QByteArray::fromHex("504b0304"))
           || head.startsWith(QByteArray::fromHex("504b0506"))
           || head.startsWith(QByteArray::fromHex("504b0708"));
}

/// 在网页内容里找 .zip 直链（先看内嵌 JSON，再看 href）。
QString findZipUrlInHtml(const QByteArray &body, const QUrl &base)
{
    if (body.isEmpty()) {
        return QString();
    }
    const QString text = QString::fromUtf8(body);

    static const QRegularExpression jsonPattern(
        QStringLiteral("\"browser_download_url\"\\s*:\\s*\"([^\"]+\\.zip[^\"]*)\""),
        QRegularExpression::CaseInsensitiveOption);
    const auto jsonMatch = jsonPattern.match(text);
    if (jsonMatch.hasMatch()) {
        const QUrl candidate = base.resolved(QUrl(jsonMatch.captured(1)));
        if (candidate.isValid()) {
            return candidate.toString();
        }
    }

    static const QRegularExpression hrefPattern(
        QStringLiteral("href\\s*=\\s*[\"']([^\"']+\\.zip(?:\\?[^\"']*)?)[\"']"),
        QRegularExpression::CaseInsensitiveOption);
    auto iterator = hrefPattern.globalMatch(text);
    while (iterator.hasNext()) {
        const auto match = iterator.next();
        const QUrl candidate = base.resolved(QUrl(match.captured(1)));
        if (candidate.isValid()) {
            return candidate.toString();
        }
    }
    return QString();
}

bool copyDirectory(const QString &from, const QString &to)
{
    QDir source(from);
    if (!source.exists()) {
        return false;
    }
    if (!QDir().mkpath(to)) {
        return false;
    }
    const QFileInfoList entries =
        source.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &entry : entries) {
        const QString target = QDir(to).filePath(entry.fileName());
        if (entry.isDir()) {
            if (!copyDirectory(entry.absoluteFilePath(), target)) {
                return false;
            }
        } else if (!QFile::copy(entry.absoluteFilePath(), target)) {
            return false;
        }
    }
    return true;
}

} // namespace

AssetService::AssetService(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
{
}

QString AssetService::rootDir() const
{
    const QString base =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString root = QDir(base).filePath(QStringLiteral("pet-assets"));
    QDir().mkpath(root);
    return root;
}

QString AssetService::typeDir(const QString &type) const
{
    const QString kind = (type == QStringLiteral("audio")) ? QStringLiteral("audio")
                                                           : QStringLiteral("image");
    const QString path = QDir(rootDir()).filePath(kind);
    QDir().mkpath(path);
    return path;
}

QJsonObject AssetService::list(const QString &type) const
{
    QJsonArray files;
    QStringList kinds;
    if (type == QStringLiteral("image") || type == QStringLiteral("audio")) {
        kinds << type;
    } else {
        kinds << QStringLiteral("image") << QStringLiteral("audio");
    }

    for (const QString &kind : kinds) {
        const QDir dir(typeDir(kind));
        const QFileInfoList entries =
            dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Time);
        for (const QFileInfo &info : entries) {
            QJsonObject item;
            item.insert(QStringLiteral("name"), info.fileName());
            item.insert(QStringLiteral("path"), info.absoluteFilePath());
            item.insert(QStringLiteral("type"), kind);
            item.insert(QStringLiteral("size"), static_cast<double>(info.size()));
            item.insert(QStringLiteral("modified"),
                        info.lastModified().toString(Qt::ISODate));
            files.append(item);
        }
    }

    QJsonObject result;
    result.insert(QStringLiteral("files"), files);
    result.insert(QStringLiteral("dir"), rootDir());
    result.insert(QStringLiteral("type"), type);
    return result;
}

QStringList AssetService::pick(QWidget *parent, const QString &type, bool multiple,
                               QString *error)
{
    const bool audio = type == QStringLiteral("audio");
    const QString filter =
        audio ? QStringLiteral("音频 (*.mp3 *.wav *.ogg *.flac *.m4a *.aac)")
              : QStringLiteral("图片 (*.png *.jpg *.jpeg *.gif *.webp *.bmp *.ico)");
    const QString title = audio ? QStringLiteral("选择音频素材")
                                : QStringLiteral("选择图片素材");

    QStringList selected;
    if (multiple && !audio) {
        selected = QFileDialog::getOpenFileNames(parent, title, typeDir(type), filter);
    } else {
        const QString file = QFileDialog::getOpenFileName(parent, title, typeDir(type),
                                                          filter);
        if (!file.isEmpty()) {
            selected.append(file);
        }
    }
    if (selected.isEmpty()) {
        return QStringList(); // 用户取消不算错误
    }

    QStringList imported;
    QString lastError;
    for (const QString &source : selected) {
        const QFileInfo info(source);
        const QString suffix = info.suffix().toLower();
        if (!suffixAllowed(type, suffix)) {
            lastError = QStringLiteral("不支持的格式：%1").arg(info.fileName());
            continue;
        }
        if (resolveLocal(info.absoluteFilePath(), nullptr)) {
            imported.append(info.absoluteFilePath());
            continue;
        }
        const QString target = uniquePath(typeDir(type), sanitizeBase(info.completeBaseName()),
                                          suffix);
        if (QFile::copy(info.absoluteFilePath(), target)) {
            imported.append(target);
        } else {
            lastError = QStringLiteral("复制失败：%1").arg(info.fileName());
        }
    }

    if (imported.isEmpty() && error) {
        *error = lastError.isEmpty() ? QStringLiteral("没有导入任何素材") : lastError;
    }
    return imported;
}

void AssetService::download(const QString &url, const QString &name, const QString &type,
                            QWidget *parent, DownloadCallback done)
{
    const QUrl remote(url);
    const QString scheme = remote.scheme().toLower();
    if (!remote.isValid() || (scheme != QStringLiteral("http")
                              && scheme != QStringLiteral("https"))) {
        done(false, QJsonObject(), QStringLiteral("只允许下载 http/https 素材"));
        return;
    }
    const QString host = remote.host().toLower();
    if (host.isEmpty()) {
        done(false, QJsonObject(), QStringLiteral("无效的下载地址"));
        return;
    }

    // 首次从某个外部域名下载素材时，必须让用户确认；同意后记住该域名。
    if (!isAllowedHost(host)) {
        const auto answer = QMessageBox::question(
            parent, QStringLiteral("允许下载素材"),
            QStringLiteral("网页请求从外部站点下载素材：\n\n%1\n\n"
                           "允许客户端从该站点下载并缓存图片/声音吗？\n"
                           "同意后会记住这个站点，下次不再询问。")
                .arg(host),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            done(false, QJsonObject(), QStringLiteral("用户拒绝了该站点的下载"));
            return;
        }
        allowHost(host);
    }

    QString suffix = QFileInfo(name).suffix().toLower();
    if (suffix.isEmpty()) {
        suffix = QFileInfo(remote.path()).suffix().toLower();
    }
    QString kind = type;
    if (kind != QStringLiteral("image") && kind != QStringLiteral("audio")) {
        kind = typeFromSuffix(suffix);
    }
    if (kind.isEmpty()) {
        done(false, QJsonObject(), QStringLiteral("无法识别素材类型（请提供 type 或带扩展名的 name）"));
        return;
    }
    if (suffix.isEmpty() || !suffixAllowed(kind, suffix)) {
        suffix = kind == QStringLiteral("audio") ? QStringLiteral("mp3")
                                                 : QStringLiteral("png");
    }

    QString base = QFileInfo(name).completeBaseName();
    if (base.isEmpty()) {
        base = QFileInfo(remote.fileName()).completeBaseName();
    }
    if (base.isEmpty()) {
        base = QStringLiteral("asset");
    }
    // 素材库里已经有同名非空文件时直接复用，避免重复下载几十 MB 的动画素材。
    const QString cachedPath =
        QDir(typeDir(kind)).filePath(sanitizeBase(base) + QLatin1Char('.') + suffix);
    const QFileInfo cachedInfo(cachedPath);
    if (cachedInfo.exists()) {
        if (cachedInfo.size() > 0 && !m_downloading.contains(cachedPath)) {
            QJsonObject result;
            result.insert(QStringLiteral("name"), cachedInfo.fileName());
            result.insert(QStringLiteral("path"), cachedInfo.absoluteFilePath());
            result.insert(QStringLiteral("type"), typeFromSuffix(suffix));
            result.insert(QStringLiteral("size"),
                          static_cast<double>(cachedInfo.size()));
            result.insert(QStringLiteral("host"), host);
            result.insert(QStringLiteral("cached"), true);
            done(true, result, QString());
            return;
        }
        QFile::remove(cachedPath); // 上次中断留下的空文件
    }

    const QString path = uniquePath(typeDir(kind), sanitizeBase(base), suffix);
    m_downloading.insert(path);

    QNetworkRequest request(remote);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("JSSpaceClient/1.6.20"));
    QNetworkReply *reply = m_network->get(request);

    auto file = QSharedPointer<QFile>::create(path);
    if (!file->open(QIODevice::WriteOnly)) {
        m_downloading.remove(path);
        reply->deleteLater();
        done(false, QJsonObject(), QStringLiteral("无法写入素材目录"));
        return;
    }
    auto total = QSharedPointer<qint64>::create(0);
    auto stalled = QSharedPointer<bool>::create(false);

    // 服务端偶尔会长时间不响应：30 秒收不到新数据就主动中断，避免页面永远停在“下载中”。
    auto *watchdog = new QTimer(reply);
    watchdog->setSingleShot(true);
    watchdog->setInterval(30000);
    connect(watchdog, &QTimer::timeout, this, [reply, stalled]() {
        if (reply->isRunning()) {
            *stalled = true;
            reply->abort();
        }
    });
    watchdog->start();

    connect(reply, &QNetworkReply::readyRead, this, [reply, file, total, watchdog]() {
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty()) {
            return;
        }
        *total += chunk.size();
        if (*total > kMaxAssetBytes) {
            reply->abort();
            return;
        }
        file->write(chunk);
        watchdog->start();
    });

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, file, total, stalled, path, host, done]() {
                file->close();
                m_downloading.remove(path);
                const auto cleanup = [&path]() { QFile::remove(path); };

                if (*stalled) {
                    cleanup();
                    reply->deleteLater();
                    done(false, QJsonObject(),
                         QStringLiteral("下载超时：30 秒没有收到数据，请检查网络后重试"));
                    return;
                }
                if (*total > kMaxAssetBytes) {
                    cleanup();
                    reply->deleteLater();
                    done(false, QJsonObject(), QStringLiteral("素材超过 20MB 限制"));
                    return;
                }
                if (reply->error() != QNetworkReply::NoError) {
                    cleanup();
                    const QString reason = reply->errorString();
                    reply->deleteLater();
                    done(false, QJsonObject(),
                         QStringLiteral("下载失败：%1").arg(reason));
                    return;
                }
                const QString contentType =
                    reply->header(QNetworkRequest::ContentTypeHeader)
                        .toString()
                        .toLower();
                if (contentType.startsWith(QStringLiteral("text/html"))) {
                    cleanup();
                    reply->deleteLater();
                    done(false, QJsonObject(),
                         QStringLiteral("下载地址返回的是网页，不是素材文件"));
                    return;
                }
                if (*total <= 0) {
                    cleanup();
                    reply->deleteLater();
                    done(false, QJsonObject(), QStringLiteral("下载到的素材是空文件"));
                    return;
                }

                const QFileInfo info(path);
                QJsonObject result;
                result.insert(QStringLiteral("name"), info.fileName());
                result.insert(QStringLiteral("path"), info.absoluteFilePath());
                result.insert(QStringLiteral("type"),
                              typeFromSuffix(info.suffix().toLower()));
                result.insert(QStringLiteral("size"),
                              static_cast<double>(info.size()));
                result.insert(QStringLiteral("host"), host);
                reply->deleteLater();
                done(true, result, QString());
            });
}

bool AssetService::removeAsset(const QString &name, QString *error)
{
    QString path;
    if (!resolveLocal(name, &path)) {
        if (error) {
            *error = QStringLiteral("素材不存在：%1").arg(name);
        }
        return false;
    }
    if (!QFile::remove(path)) {
        if (error) {
            *error = QStringLiteral("无法删除素材：%1").arg(name);
        }
        return false;
    }
    return true;
}

bool AssetService::resolveLocal(const QString &value, QString *fullPath) const
{
    QString text = value.trimmed();
    if (text.isEmpty()) {
        return false;
    }
    if (text.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) {
        text = QUrl(text).toLocalFile();
    }

    const QFileInfo direct(text);
    QString absolute;
    if (direct.isAbsolute()) {
        absolute = direct.absoluteFilePath();
    } else {
        absolute = QFileInfo(QDir(rootDir()).filePath(text)).absoluteFilePath();
        if (!QFileInfo::exists(absolute)) {
            absolute = QFileInfo(QDir(typeDir(QStringLiteral("image"))).filePath(text))
                           .absoluteFilePath();
        }
        if (!QFileInfo::exists(absolute)) {
            absolute = QFileInfo(QDir(typeDir(QStringLiteral("audio"))).filePath(text))
                           .absoluteFilePath();
        }
    }

    const QString cleaned = QDir::cleanPath(absolute);
    const QString root = QDir::cleanPath(rootDir());
    if (cleaned.compare(root, Qt::CaseInsensitive) != 0
        && !cleaned.startsWith(root + QLatin1Char('/'), Qt::CaseInsensitive)) {
        return false;
    }
    const QFileInfo info(cleaned);
    if (!info.exists() || !info.isFile()) {
        return false;
    }
    if (fullPath) {
        *fullPath = info.absoluteFilePath();
    }
    return true;
}

QString AssetService::modelRootDir() const
{
    const QString base =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString root = QDir(base).filePath(QStringLiteral("live2d-assets"));
    QDir().mkpath(root);
    return root;
}

QStringList AssetService::modelNames() const
{
    QStringList names;
    const QDir root(modelRootDir());
    const QFileInfoList dirs =
        root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &dir : dirs) {
        if (dir.fileName().startsWith(QLatin1Char('.'))) {
            continue;
        }
        if (!findModelJsonIn(dir.absoluteFilePath()).isEmpty()) {
            names.append(dir.fileName());
        }
    }
    return names;
}

QString AssetService::findModelJson(const QString &name) const
{
    const QString clean = sanitizeBase(name);
    if (clean.isEmpty()) {
        return QString();
    }
    return findModelJsonIn(QDir(modelRootDir()).filePath(clean));
}

bool AssetService::removeModel(const QString &name, QString *error)
{
    const QString clean = sanitizeBase(name);
    if (clean.isEmpty() || name.contains(QLatin1Char('/'))
        || name.contains(QLatin1Char('\\'))) {
        if (error) {
            *error = QStringLiteral("模型名称不合法");
        }
        return false;
    }
    const QString dir = QDir(modelRootDir()).filePath(clean);
    if (!QFileInfo(dir).isDir()) {
        if (error) {
            // 常见于「下载没成功就调删除」，把原因说清楚一点。
            *error = QStringLiteral("模型不存在：%1（可能还没下载成功，或模型名与下载时不一致）")
                         .arg(name);
        }
        return false;
    }
    if (!QDir(dir).removeRecursively()) {
        if (error) {
            *error = QStringLiteral("无法删除模型：%1").arg(name);
        }
        return false;
    }
    return true;
}

void AssetService::downloadModel(const QString &url, const QString &name,
                                 QWidget *parent, DownloadCallback done)
{
    const QUrl remote(url);
    const QString scheme = remote.scheme().toLower();
    if (!remote.isValid()
        || (scheme != QStringLiteral("http") && scheme != QStringLiteral("https"))) {
        done(false, QJsonObject(), QStringLiteral("只允许下载 http/https 模型包"));
        return;
    }
    const QString host = remote.host().toLower();
    if (host.isEmpty()) {
        done(false, QJsonObject(), QStringLiteral("无效的下载地址"));
        return;
    }

    if (!isAllowedHost(host)) {
        const auto answer = QMessageBox::question(
            parent, QStringLiteral("允许下载 Live2D 模型"),
            QStringLiteral("网页请求从外部站点下载 Live2D 模型：\n\n%1\n\n"
                           "模型包会被解压并保存在本机，同意后记住这个站点。")
                .arg(host),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            done(false, QJsonObject(), QStringLiteral("用户拒绝了该站点的下载"));
            return;
        }
        allowHost(host);
    }

    QString base = QFileInfo(name).completeBaseName();
    if (base.isEmpty()) {
        base = QFileInfo(remote.fileName()).completeBaseName();
    }
    base = sanitizeBase(base);
    if (base.isEmpty()) {
        base = QStringLiteral("model");
    }

    const QString root = modelRootDir();
    const QString finalDir = QDir(root).filePath(base);

    // 同名模型已存在且结构完整时直接复用，避免每次创建都重新下载几十 MB。
    const QString cachedJson = findModelJsonIn(finalDir);
    if (!cachedJson.isEmpty()) {
        QJsonObject result;
        result.insert(QStringLiteral("name"), base);
        result.insert(QStringLiteral("dir"), finalDir);
        result.insert(QStringLiteral("model"),
                      QFileInfo(cachedJson).completeBaseName());
        result.insert(QStringLiteral("cached"), true);
        done(true, result, QString());
        return;
    }
    if (QFileInfo::exists(finalDir)) {
        QDir(finalDir).removeRecursively(); // 上次失败留下的残缺目录
    }

    // 网页经常把「模型详情页 / GitHub 仓库页 / 发布页」直接当下载地址传过来。
    // 先归一化成文件地址；GitHub 页面则去 releases 接口里挑 .zip 资产。
    const QUrl normalized(normalizeModelUrl(remote));
    appendDownloadLog(QStringLiteral("请求下载：%1（原始 %2）").arg(normalized.toString(),
                                                                  remote.toString()));

    // 仓库/目录页 → 先下整仓 zip；模型目录会在解压后按名字挑出来。
    const QString archiveUrl = githubArchiveUrlFor(normalized);
    if (!archiveUrl.isEmpty()) {
        appendDownloadLog(QStringLiteral("按 GitHub 仓库整包下载：%1").arg(archiveUrl));
        fetchModelPackage(QUrl(archiveUrl), base, finalDir, done, 0);
        return;
    }

    if (isGitHubPageUrl(normalized)) {
        resolveGitHubAsset(normalized,
                           [this, base, finalDir, done](const QUrl &asset, const QString &error) {
                               if (asset.isEmpty()) {
                                   done(false, QJsonObject(), error);
                                   return;
                               }
                               fetchModelPackage(asset, base, finalDir, done, 0);
                           });
        return;
    }
    fetchModelPackage(QUrl(normalized), base, finalDir, done, 0);
}

void AssetService::resolveGitHubAsset(const QUrl &pageUrl, UrlCallback done)
{
    const QStringList parts = pageUrl.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.size() < 2) {
        done(QUrl(), QStringLiteral("GitHub 地址里缺少仓库名"));
        return;
    }
    const QString owner = parts.at(0);
    const QString repo = parts.at(1);

    QString api = QStringLiteral("https://api.github.com/repos/%1/%2/releases/latest")
                      .arg(owner, repo);
    for (int i = 2; i + 1 < parts.size(); ++i) {
        if (parts.at(i) == QStringLiteral("tag")) {
            api = QStringLiteral("https://api.github.com/repos/%1/%2/releases/tags/%3")
                      .arg(owner, repo, parts.at(i + 1));
            break;
        }
    }

    QNetworkRequest request((QUrl(api)));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(20000);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("JSSpaceClient/1.6.20"));
    request.setRawHeader("Accept", "application/vnd.github+json");
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [reply, done]() {
        const QByteArray body = reply->readAll();
        const QNetworkReply::NetworkError error = reply->error();
        const QString errorText = reply->errorString();
        reply->deleteLater();

        if (error != QNetworkReply::NoError) {
            done(QUrl(), QStringLiteral("解析 GitHub 发布页失败：%1").arg(errorText));
            return;
        }
        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (document.isNull() || !document.isObject()) {
            done(QUrl(), QStringLiteral("GitHub 返回的内容无法解析"));
            return;
        }

        QString preferred;
        QStringList zipUrls;
        QStringList zipNames;
        const QJsonArray assets = document.object().value(QStringLiteral("assets")).toArray();
        for (const QJsonValue &value : assets) {
            const QJsonObject asset = value.toObject();
            const QString name = asset.value(QStringLiteral("name")).toString();
            const QString url = asset.value(QStringLiteral("browser_download_url")).toString();
            if (url.isEmpty() || !name.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive)) {
                continue;
            }
            zipUrls.append(url);
            zipNames.append(name);
            if (preferred.isEmpty()) {
                const QString lower = name.toLower();
                if (lower.contains(QLatin1String("live2d"))
                    || lower.contains(QLatin1String("model3"))
                    || lower.contains(QLatin1String("model"))) {
                    preferred = url;
                }
            }
        }

        if (!preferred.isEmpty()) {
            done(QUrl(preferred), QString());
            return;
        }
        if (zipUrls.size() == 1) {
            // 只有一个 zip 就没什么好纠结的。
            done(QUrl(zipUrls.first()), QString());
            return;
        }
        if (zipUrls.isEmpty()) {
            done(QUrl(), QStringLiteral("这个 GitHub 发布页里没有 .zip 模型包"));
            return;
        }
        // 多个 zip 且名字里没有 live2d/model：不瞎猜，让网页直接给资源直链。
        done(QUrl(), QStringLiteral("这个发布页有 %1 个 zip，无法判断哪个是模型包（%2）。"
                                    "请直接传该资源的直链。")
                       .arg(zipUrls.size())
                       .arg(zipNames.mid(0, 6).join(QStringLiteral("、"))));
    });
}

void AssetService::fetchModelPackage(const QUrl &remote, const QString &base,
                                     const QString &finalDir, DownloadCallback done, int depth)
{
    const QString root = modelRootDir();
    const QString zipPath = QDir(root).filePath(QLatin1Char('.') + base
                                                + QStringLiteral(".zip.part"));
    QFile::remove(zipPath);

    QNetworkRequest request(remote);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("JSSpaceClient/1.6.20"));
    QNetworkReply *reply = m_network->get(request);

    auto file = QSharedPointer<QFile>::create(zipPath);
    if (!file->open(QIODevice::WriteOnly)) {
        reply->deleteLater();
        done(false, QJsonObject(), QStringLiteral("无法写入模型目录"));
        return;
    }
    auto total = QSharedPointer<qint64>::create(0);
    auto stalled = QSharedPointer<bool>::create(false);

    auto *watchdog = new QTimer(reply);
    watchdog->setSingleShot(true);
    watchdog->setInterval(60000);
    connect(watchdog, &QTimer::timeout, this, [reply, stalled]() {
        if (reply->isRunning()) {
            *stalled = true;
            reply->abort();
        }
    });
    watchdog->start();

    connect(reply, &QNetworkReply::readyRead, this,
            [reply, file, total, watchdog]() {
                const QByteArray chunk = reply->readAll();
                if (chunk.isEmpty()) {
                    return;
                }
                *total += chunk.size();
                if (*total > kMaxModelPackageBytes) {
                    reply->abort();
                    return;
                }
                file->write(chunk);
                watchdog->start();
            });

    connect(reply, &QNetworkReply::finished, this,
            [this, reply, file, total, stalled, zipPath, root, finalDir, base, done, depth]() {
                file->close();
                const auto cleanupZip = [&zipPath]() { QFile::remove(zipPath); };

                if (*stalled) {
                    cleanupZip();
                    reply->deleteLater();
                    done(false, QJsonObject(),
                         QStringLiteral("下载超时：60 秒没有收到数据，请检查网络后重试"));
                    return;
                }
                if (*total > kMaxModelPackageBytes) {
                    cleanupZip();
                    reply->deleteLater();
                    done(false, QJsonObject(), QStringLiteral("模型包超过 100MB 限制"));
                    return;
                }
                if (reply->error() != QNetworkReply::NoError) {
                    cleanupZip();
                    const int status =
                        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    const QString reason = reply->errorString();
                    const QString where = reply->url().toString();
                    appendDownloadLog(QStringLiteral("网络错误 status=%1 reason=%2 url=%3")
                                          .arg(status)
                                          .arg(reason, where));
                    reply->deleteLater();
                    done(false, QJsonObject(),
                         QStringLiteral("下载失败（HTTP %1）：%2　地址：%3")
                             .arg(status)
                             .arg(reason, where));
                    return;
                }
                if (*total <= 0) {
                    cleanupZip();
                    reply->deleteLater();
                    appendDownloadLog(QStringLiteral("空响应 url=%1").arg(reply->url().toString()));
                    done(false, QJsonObject(), QStringLiteral("下载到的模型包是空文件"));
                    return;
                }

                const QString contentType =
                    reply->header(QNetworkRequest::ContentTypeHeader)
                        .toString()
                        .toLower();
                appendDownloadLog(QStringLiteral("收到 %1 字节 content-type=%2 url=%3")
                                      .arg(*total)
                                      .arg(contentType.isEmpty() ? QStringLiteral("(无)") : contentType,
                                           reply->url().toString()));
                // 以文件头为准判断 zip：很多站点把 zip 标成 octet-stream，
                // 也有把网页当下载地址的情况。
                if (!fileLooksLikeZip(zipPath)) {
                    QByteArray body;
                    QFile probe(zipPath);
                    if (probe.open(QIODevice::ReadOnly)) {
                        body = probe.read(1024 * 1024);
                    }
                    const QString zipUrl = findZipUrlInHtml(body, reply->url());
                    if (depth < 1 && !zipUrl.isEmpty()
                        && zipUrl != reply->url().toString()) {
                        // 页面里找到了真正的 zip：重试一次，只允许一层。
                        cleanupZip();
                        reply->deleteLater();
                        fetchModelPackage(QUrl(zipUrl), base, finalDir, done, depth + 1);
                        return;
                    }
                    cleanupZip();
                    reply->deleteLater();
                    const QByteArray head = body.left(16);
                    appendDownloadLog(QStringLiteral("不是 zip：content-type=%1 head=%2 url=%3")
                                          .arg(contentType.isEmpty() ? QStringLiteral("(无)")
                                                                     : contentType,
                                               QString::fromLatin1(head.toHex()),
                                               reply->url().toString()));
                    const QString hint =
                        contentType.startsWith(QStringLiteral("text/html"))
                            ? QStringLiteral("这个地址返回的是网页，不是模型包")
                            : QStringLiteral("下载到的文件不是 zip 模型包");
                    done(false, QJsonObject(),
                         QStringLiteral("%1（HTTP %2，%3 字节，content-type %4，开头 %5）。"
                                        "请传 .zip 直链：GitHub 用 raw 链接或 Release "
                                        "资源地址；模型在仓库目录里的话直接传目录页地址。")
                             .arg(hint)
                             .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)
                                      .toInt())
                             .arg(*total)
                             .arg(contentType.isEmpty() ? QStringLiteral("未知") : contentType,
                                  QString::fromLatin1(head.toHex())));
                    return;
                }
                reply->deleteLater();

                // Windows 10 1803+ 自带 bsdtar，可直接解压 zip，避免引入第三方解压库。
                const QString tar = QStandardPaths::findExecutable(QStringLiteral("tar"));
                if (tar.isEmpty()) {
                    cleanupZip();
                    done(false, QJsonObject(),
                         QStringLiteral("系统缺少 tar，无法解压模型包"));
                    return;
                }
                const QString tmpRoot =
                    QDir(root).filePath(QStringLiteral(".tmp-%1-%2")
                                            .arg(base)
                                            .arg(QDateTime::currentMSecsSinceEpoch()));
                QDir().mkpath(tmpRoot);

                auto *process = new QProcess(this);
                process->setProgram(tar);
                process->setArguments({QStringLiteral("-xf"), zipPath,
                                       QStringLiteral("-C"), tmpRoot});
                connect(process,
                        QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                        this,
                        [process, zipPath, tmpRoot, finalDir, base, done](
                            int exitCode, QProcess::ExitStatus status) {
                            const QString stderrText =
                                QString::fromLocal8Bit(process->readAllStandardError())
                                    .trimmed();
                            process->deleteLater();
                            QFile::remove(zipPath);

                            const auto fail = [&tmpRoot, &zipPath, &done](const QString &message) {
                                QDir(tmpRoot).removeRecursively();
                                QFile::remove(zipPath);
                                appendDownloadLog(QStringLiteral("失败：%1").arg(message));
                                done(false, QJsonObject(), message);
                            };

                            if (status != QProcess::NormalExit || exitCode != 0) {
                                appendDownloadLog(
                                    QStringLiteral("tar 解压失败（退出码 %1）：%2")
                                        .arg(exitCode)
                                        .arg(stderrText.left(400)));
                                fail(QStringLiteral("解压模型包失败：%1")
                                         .arg(stderrText.isEmpty()
                                                  ? QStringLiteral("未知错误")
                                                  : stderrText));
                                return;
                            }

                            // 防止 zip 路径穿越：解压结果必须全部位于临时目录内。
                            const QString canonicalRoot =
                                QFileInfo(tmpRoot).canonicalFilePath();
                            qint64 extracted = 0;
                            QDirIterator it(tmpRoot, QDir::Files | QDir::NoDotAndDotDot,
                                            QDirIterator::Subdirectories);
                            while (it.hasNext()) {
                                const QFileInfo info(it.next());
                                extracted += info.size();
                                if (extracted > kMaxModelExtractedBytes) {
                                    fail(QStringLiteral("解压后的模型超过 512MB 限制"));
                                    return;
                                }
                                const QString canonical = info.canonicalFilePath();
                                if (canonicalRoot.isEmpty()
                                    || !canonical.startsWith(canonicalRoot
                                                             + QLatin1Char('/'))) {
                                    fail(QStringLiteral("模型包目录结构不合法"));
                                    return;
                                }
                            }

                            // 整仓下载时模型可能埋在 repo/models/x/x.model3.json，
                            // 所以搜到 4 层，并优先选路径里带模型名的那个。
                            const QString json = findModelJsonIn(tmpRoot, 4, base);
                            if (json.isEmpty()) {
                                fail(QStringLiteral("模型包里没有 .model3.json"
                                                    "（只支持 Cubism 3/4 模型）"));
                                return;
                            }
                            appendDownloadLog(QStringLiteral("找到模型描述：%1").arg(json));
                            const QString sourceDir =
                                QFileInfo(json).absolutePath();

                            if (QFileInfo::exists(finalDir)) {
                                QDir(finalDir).removeRecursively();
                            }
                            bool moved = false;
                            if (sourceDir == tmpRoot) {
                                moved = QDir().rename(tmpRoot, finalDir);
                            } else {
                                moved = QDir().rename(sourceDir, finalDir);
                            }
                            if (!moved) {
                                if (!copyDirectory(sourceDir, finalDir)) {
                                    fail(QStringLiteral("无法保存模型目录"));
                                    return;
                                }
                            }
                            if (QDir(tmpRoot).exists()) {
                                QDir(tmpRoot).removeRecursively();
                            }
                            const QString savedJson = findModelJsonIn(finalDir, 4, base);
                            if (savedJson.isEmpty()) {
                                QDir(finalDir).removeRecursively();
                                done(false, QJsonObject(),
                                     QStringLiteral("模型保存后校验失败"));
                                return;
                            }

                            QJsonObject result;
                            result.insert(QStringLiteral("name"), base);
                            result.insert(QStringLiteral("dir"), finalDir);
                            result.insert(QStringLiteral("model"),
                                          QFileInfo(savedJson).completeBaseName());
                            result.insert(QStringLiteral("cached"), false);
                            appendDownloadLog(QStringLiteral("成功：%1 → %2").arg(base, finalDir));
                            done(true, result, QString());
                        });
                process->start();
            });
}

QString AssetService::typeFromSuffix(const QString &suffix)
{
    if (imageSuffixes().contains(suffix)) {
        return QStringLiteral("image");
    }
    if (audioSuffixes().contains(suffix)) {
        return QStringLiteral("audio");
    }
    return QString();
}

bool AssetService::suffixAllowed(const QString &type, const QString &suffix) const
{
    if (type == QStringLiteral("audio")) {
        return audioSuffixes().contains(suffix);
    }
    return imageSuffixes().contains(suffix);
}

bool AssetService::isAllowedHost(const QString &host) const
{
    const QStringList hosts =
        QSettings().value(QStringLiteral("assets/allowedHosts")).toStringList();
    for (const QString &item : hosts) {
        if (item.compare(host, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

void AssetService::allowHost(const QString &host)
{
    QSettings settings;
    QStringList hosts = settings.value(QStringLiteral("assets/allowedHosts")).toStringList();
    bool exists = false;
    for (const QString &item : hosts) {
        if (item.compare(host, Qt::CaseInsensitive) == 0) {
            exists = true;
            break;
        }
    }
    if (!exists) {
        hosts.append(host);
        settings.setValue(QStringLiteral("assets/allowedHosts"), hosts);
    }
}

QString AssetService::uniquePath(const QString &dir, const QString &base,
                                 const QString &suffix) const
{
    const QDir directory(dir);
    QString candidate = directory.filePath(base + QLatin1Char('.') + suffix);
    int index = 2;
    while (QFileInfo::exists(candidate)) {
        candidate = directory.filePath(
            QStringLiteral("%1-%2.%3").arg(base).arg(index++).arg(suffix));
    }
    return candidate;
}

QString AssetService::sanitizeBase(const QString &name) const
{
    QString base = name.trimmed();
    // \p{L} / \p{N} 覆盖中文等 Unicode 字母与数字，其余字符替换成下划线。
    base.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}_-]")),
                 QStringLiteral("_"));
    while (base.startsWith(QLatin1Char('_'))) {
        base.remove(0, 1);
    }
    if (base.size() > 60) {
        base = base.left(60);
    }
    return base.isEmpty() ? QStringLiteral("asset") : base;
}
