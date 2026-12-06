#include "updater.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QVersionNumber>

namespace {

const char kReleasesApi[] =
    "https://api.github.com/repos/Miempire/jsspace/releases/latest";
const char kReleasesPage[] =
    "https://github.com/Miempire/jsspace/releases/latest";
const char kUserAgent[] = "JSSpaceClient-UpdateChecker/1.0";

QString normalizeVersion(QString value)
{
    value = value.trimmed();
    if (value.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
        value.remove(0, 1);
    }
    return value.trimmed();
}

/// 优先取固定的安装包名，其余带 setup 的 exe 作为兜底。
QUrl pickDownloadUrl(const QJsonArray &assets, qint64 *size)
{
    QUrl fallback;
    for (const QJsonValue &value : assets) {
        const QJsonObject asset = value.toObject();
        const QString name = asset.value(QStringLiteral("name")).toString();
        const QUrl url(asset.value(QStringLiteral("browser_download_url")).toString());
        if (!url.isValid()) {
            continue;
        }
        const qint64 assetSize =
            static_cast<qint64>(asset.value(QStringLiteral("size")).toDouble());
        if (name.compare(QStringLiteral("JSSpace-windows-setup.exe"), Qt::CaseInsensitive) == 0) {
            if (size) {
                *size = assetSize;
            }
            return url;
        }
        if (fallback.isEmpty() && name.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)
            && name.contains(QStringLiteral("setup"), Qt::CaseInsensitive)) {
            fallback = url;
            if (size) {
                *size = assetSize;
            }
        }
    }
    return fallback;
}

} // namespace

Updater::Updater(const QString &currentVersion, QObject *parent)
    : QObject(parent)
    , m_currentVersion(normalizeVersion(currentVersion))
    , m_network(new QNetworkAccessManager(this))
{
}

Updater::~Updater()
{
    // 先断开回调再中止请求，避免析构过程中再触发 checkFinished/downloadFinished。
    if (m_checkReply) {
        m_checkReply->disconnect(this);
        m_checkReply->abort();
    }
    if (m_downloadReply) {
        m_downloadReply->disconnect(this);
        m_downloadReply->abort();
    }
    if (m_downloadFile) {
        m_downloadFile->close();
        delete m_downloadFile;
        m_downloadFile = nullptr;
    }
}

bool Updater::isDownloading() const
{
    return m_downloadReply != nullptr;
}

/// 更新请求同样遵循客户端的系统代理（Xray 会写入 WinINET）。
void Updater::applySystemProxy(const QUrl &url)
{
    const QList<QNetworkProxy> proxies =
        QNetworkProxyFactory::systemProxyForQuery(QNetworkProxyQuery(url));
    if (!proxies.isEmpty() && proxies.first().type() != QNetworkProxy::NoProxy) {
        m_network->setProxy(proxies.first());
    } else {
        m_network->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    }
}

void Updater::checkForUpdates()
{
    if (m_checkReply) {
        return;
    }

    const QUrl url(QString::fromLatin1(kReleasesApi));
    applySystemProxy(url);

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(kUserAgent));
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(15000);

    m_checkReply = m_network->get(request);
    connect(m_checkReply, &QNetworkReply::finished, this,
            [this]() { handleCheckReply(m_checkReply); });
}

void Updater::handleCheckReply(QNetworkReply *reply)
{
    if (!reply) {
        return;
    }
    const QNetworkReply::NetworkError networkError = reply->error();
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString networkErrorText = reply->errorString();
    const QByteArray payload = reply->readAll();
    reply->deleteLater();
    if (m_checkReply == reply) {
        m_checkReply = nullptr;
    }

    if (networkError != QNetworkReply::NoError || status < 200 || status >= 300) {
        QString error;
        if (networkError == QNetworkReply::OperationCanceledError) {
            error = QStringLiteral("检查更新已取消");
        } else if (status == 404) {
            error = QStringLiteral("仓库尚未发布可用版本");
        } else if (status == 403) {
            error = QStringLiteral("GitHub 接口访问受限，请稍后重试");
        } else if (status > 0) {
            error = QStringLiteral("更新服务器返回 HTTP %1").arg(status);
        } else {
            error = QStringLiteral("无法连接 GitHub：%1").arg(networkErrorText);
        }
        emit checkFinished(false, false, QString(), QString(), QUrl(), QUrl(), 0, error);
        return;
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        emit checkFinished(false, false, QString(), QString(), QUrl(), QUrl(), 0,
                           QStringLiteral("更新信息解析失败"));
        return;
    }

    const QJsonObject root = doc.object();
    const QString version = normalizeVersion(root.value(QStringLiteral("tag_name")).toString());
    const QString notes = root.value(QStringLiteral("body")).toString();
    QUrl releaseUrl(root.value(QStringLiteral("html_url")).toString());
    if (releaseUrl.isEmpty()) {
        releaseUrl = QUrl(QString::fromLatin1(kReleasesPage));
    }

    qint64 size = 0;
    const QUrl downloadUrl =
        pickDownloadUrl(root.value(QStringLiteral("assets")).toArray(), &size);

    const QVersionNumber current = QVersionNumber::fromString(m_currentVersion);
    const QVersionNumber latest = QVersionNumber::fromString(version);
    bool available = false;
    if (latest.isValid() && current.isValid()) {
        available = latest > current;
    } else if (!version.isEmpty()) {
        available = version != m_currentVersion;
    }

    emit checkFinished(true, available, version, notes, downloadUrl, releaseUrl, size,
                       QString());
}

void Updater::download(const QUrl &url, qint64 expectedSize)
{
    if (!url.isValid() || m_downloadReply) {
        return;
    }

    const QString dir =
        QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
            .filePath(QStringLiteral("jsspace-update"));
    QDir().mkpath(dir);

    QString fileName = url.fileName();
    if (!fileName.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
        fileName = QStringLiteral("JSSpace-windows-setup.exe");
    }
    m_downloadPath = QDir(dir).filePath(fileName);

    // 重新下载时先删掉旧文件，避免安装到过期版本。
    QFile::remove(m_downloadPath);
    m_downloadFile = new QFile(m_downloadPath);
    if (!m_downloadFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        delete m_downloadFile;
        m_downloadFile = nullptr;
        emit downloadFinished(false, QString(),
                              QStringLiteral("无法写入临时文件：%1").arg(m_downloadPath));
        return;
    }
    m_expectedSize = expectedSize;

    applySystemProxy(url);

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(kUserAgent));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(60000);

    m_downloadReply = m_network->get(request);
    connect(m_downloadReply, &QNetworkReply::readyRead, this, [this]() {
        if (m_downloadReply && m_downloadFile) {
            m_downloadFile->write(m_downloadReply->readAll());
        }
    });
    connect(m_downloadReply, &QNetworkReply::downloadProgress, this,
            [this](qint64 received, qint64 total) { emit downloadProgress(received, total); });
    connect(m_downloadReply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply *reply = m_downloadReply;
        m_downloadReply = nullptr;
        if (!reply) {
            return;
        }
        if (m_downloadFile) {
            if (reply->error() == QNetworkReply::NoError) {
                m_downloadFile->write(reply->readAll());
            }
            m_downloadFile->flush();
            m_downloadFile->close();
        }

        const QNetworkReply::NetworkError networkError = reply->error();
        const QString networkErrorText = reply->errorString();
        const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const qint64 written = m_downloadFile ? m_downloadFile->size() : 0;
        delete m_downloadFile;
        m_downloadFile = nullptr;
        reply->deleteLater();

        QString error;
        bool ok = false;
        if (networkError == QNetworkReply::OperationCanceledError) {
            error = QStringLiteral("已取消下载");
        } else if (networkError != QNetworkReply::NoError || status >= 400) {
            error = QStringLiteral("下载失败：%1").arg(networkErrorText);
        } else if (written <= 0) {
            error = QStringLiteral("下载内容为空");
        } else if (m_expectedSize > 0 && written != m_expectedSize) {
            error = QStringLiteral("安装包不完整（%1 / %2 字节）").arg(written).arg(m_expectedSize);
        } else {
            ok = true;
        }

        if (ok) {
            emit downloadFinished(true, m_downloadPath, QString());
        } else {
            QFile::remove(m_downloadPath);
            emit downloadFinished(false, QString(), error);
        }
    });
}

void Updater::cancelDownload()
{
    if (m_downloadReply) {
        m_downloadReply->abort();
    }
}
