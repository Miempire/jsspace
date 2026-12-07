#include "asset_service.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QSharedPointer>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

namespace {

constexpr qint64 kMaxAssetBytes = 20 * 1024 * 1024; // 单个素材最大 20MB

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
                      QStringLiteral("JSSpaceClient/1.6.17"));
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
