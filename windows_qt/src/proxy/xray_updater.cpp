#include "xray_updater.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <QUrl>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "xray_core.h"

namespace {

/// 官方发行包名，随架构变化。
QString assetForArchitecture()
{
    return XrayCore::targetArchitecture() == QStringLiteral("arm64")
               ? QStringLiteral("Xray-windows-arm64-v8a.zip")
               : QStringLiteral("Xray-windows-64.zip");
}

} // namespace

int compareXrayVersion(const QString &left, const QString &right)
{
    const auto parts = [](const QString &text) {
        QString value = text.trimmed();
        if (value.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
            value = value.mid(1);
        }
        QStringList out;
        const QStringList chunks = value.split(QLatin1Char('.'), Qt::SkipEmptyParts);
        for (const QString &chunk : chunks) {
            const QString digits =
                QString(chunk).remove(QRegularExpression(QStringLiteral("[^0-9]")));
            out.append(digits.isEmpty() ? QStringLiteral("0") : digits);
        }
        return out;
    };

    const QStringList a = parts(left);
    const QStringList b = parts(right);
    const int count = static_cast<int>(qMax(a.size(), b.size()));
    for (int i = 0; i < count; ++i) {
        const int va = a.value(i).toInt();
        const int vb = b.value(i).toInt();
        if (va != vb) {
            return va < vb ? -1 : 1;
        }
    }
    return 0;
}

XrayUpdater::XrayUpdater(QObject *parent)
    : QObject(parent)
{
    m_network = new QNetworkAccessManager(this);
    // 内核更新走直连：本地代理可能正是因为内核异常才需要更新。
    m_network->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
}

QString XrayUpdater::assetNameForArch()
{
    return assetForArchitecture();
}

QString XrayUpdater::workDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                        + QStringLiteral("/proxy/update");
    QDir().mkpath(dir);
    return dir;
}

void XrayUpdater::fail(const QString &message)
{
    m_busy = false;
    emit failed(message);
}

void XrayUpdater::checkLatest()
{
    if (m_busy) {
        return;
    }
    m_busy = true;
    QNetworkRequest request(
        QUrl(QStringLiteral("https://api.github.com/repos/XTLS/Xray-core/releases/latest")));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(20000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("JSSpace-Updater/1.0"));
    request.setRawHeader("Accept", "application/vnd.github+json");
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() { handleCheck(reply); });
}

void XrayUpdater::handleCheck(QNetworkReply *reply)
{
    const QByteArray payload = reply->readAll();
    const QNetworkReply::NetworkError error = reply->error();
    const QString errorText = reply->errorString();
    reply->deleteLater();

    if (error != QNetworkReply::NoError) {
        fail(QStringLiteral("检查更新失败：%1").arg(errorText));
        return;
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
    if (document.isNull() || !document.isObject()) {
        fail(QStringLiteral("更新接口返回的内容无法解析：%1").arg(parseError.errorString()));
        return;
    }
    const QJsonObject root = document.object();
    const QString tag = root.value(QStringLiteral("tag_name")).toString();
    if (tag.isEmpty()) {
        fail(QStringLiteral("更新接口没有返回版本号"));
        return;
    }

    const QString wanted = assetForArchitecture();
    QString url;
    QString assetName;
    const QJsonArray assets = root.value(QStringLiteral("assets")).toArray();
    for (const QJsonValue &value : assets) {
        const QJsonObject asset = value.toObject();
        const QString name = asset.value(QStringLiteral("name")).toString();
        if (name.compare(wanted, Qt::CaseInsensitive) == 0) {
            url = asset.value(QStringLiteral("browser_download_url")).toString();
            assetName = name;
            break;
        }
    }
    if (url.isEmpty()) {
        // 名字对不上时退一步：找包含 windows 与架构关键字的包。
        const QString keyword = XrayCore::targetArchitecture() == QStringLiteral("arm64")
                                    ? QStringLiteral("windows-arm64")
                                    : QStringLiteral("windows-64");
        for (const QJsonValue &value : assets) {
            const QJsonObject asset = value.toObject();
            const QString name = asset.value(QStringLiteral("name")).toString().toLower();
            if (name.contains(keyword) && name.endsWith(QLatin1String(".zip"))) {
                url = asset.value(QStringLiteral("browser_download_url")).toString();
                assetName = asset.value(QStringLiteral("name")).toString();
                break;
            }
        }
    }
    if (url.isEmpty()) {
        fail(QStringLiteral("最新版本 %1 里没有找到 %2 对应的安装包").arg(tag, wanted));
        return;
    }

    m_busy = false;
    emit latestRelease(tag, assetName, url);
}

void XrayUpdater::install(const QString &downloadUrl, const QString &targetDir,
                          const QString &tag)
{
    if (m_busy) {
        return;
    }
    m_busy = true;
    m_pendingTag = tag;
    m_pendingUrl = downloadUrl;
    m_targetDir = targetDir;
    QDir().mkpath(workDir());
    m_zipPath = workDir() + QStringLiteral("/xray-update.zip");

    QNetworkRequest request((QUrl(downloadUrl)));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(120000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("JSSpace-Updater/1.0"));
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::downloadProgress, this, &XrayUpdater::progress);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() { handleDownload(reply); });
}

void XrayUpdater::handleDownload(QNetworkReply *reply)
{
    const QByteArray payload = reply->readAll();
    const QNetworkReply::NetworkError error = reply->error();
    const QString errorText = reply->errorString();
    reply->deleteLater();

    if (error != QNetworkReply::NoError) {
        fail(QStringLiteral("下载内核失败：%1").arg(errorText));
        return;
    }
    if (payload.isEmpty()) {
        fail(QStringLiteral("下载到的内核压缩包是空的"));
        return;
    }

    QFile file(m_zipPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(QStringLiteral("无法写入临时文件：%1").arg(file.errorString()));
        return;
    }
    file.write(payload);
    file.close();

    extractArchive(m_zipPath, m_pendingTag);
}

void XrayUpdater::extractArchive(const QString &zipPath, const QString &tag)
{
    m_extractDir = workDir() + QStringLiteral("/extract");
    QDir(m_extractDir).removeRecursively();
    QDir().mkpath(m_extractDir);
    m_zipPath = zipPath;
    m_pendingTag = tag;
    m_extractFallbackTried = false;

    // Windows 10 起自带 bsdtar，能直接解 zip，比 powershell 快得多。
    runExtractor(QStringLiteral("tar"),
                 {QStringLiteral("-xf"), zipPath, QStringLiteral("-C"), m_extractDir}, true);
}

void XrayUpdater::runExtractor(const QString &program, const QStringList &arguments, bool fallback)
{
    auto *process = new QProcess(this);
    process->setProgram(program);
    process->setArguments(arguments);
#ifdef Q_OS_WIN
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
        args->startupInfo->dwFlags = STARTF_USESHOWWINDOW;
        args->startupInfo->wShowWindow = SW_HIDE;
    });
#endif
    connect(process, &QProcess::finished, this,
            [this, process, fallback](int exitCode, QProcess::ExitStatus status) {
                Q_UNUSED(status)
                process->deleteLater();
                if (exitCode == 0) {
                    copyInto(m_extractDir, m_pendingTag);
                    return;
                }
                if (fallback && !m_extractFallbackTried) {
                    m_extractFallbackTried = true;
                    const QString script =
                        QStringLiteral("Expand-Archive -LiteralPath '%1' -DestinationPath '%2' -Force")
                            .arg(QDir::toNativeSeparators(m_zipPath),
                                 QDir::toNativeSeparators(m_extractDir));
                    runExtractor(QStringLiteral("powershell"),
                                 {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                                  QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                                  QStringLiteral("-Command"), script},
                                 false);
                    return;
                }
                fail(QStringLiteral("解压内核压缩包失败（退出码 %1）").arg(exitCode));
            });
    process->start();
    if (!process->waitForStarted(5000)) {
        fail(QStringLiteral("无法启动解压程序 %1").arg(program));
        process->deleteLater();
    }
}

void XrayUpdater::copyInto(const QString &sourceDir, const QString &tag)
{
    // 有的压缩包会在里面再套一层目录，这里兼容一层。
    QString root = sourceDir;
    if (!QFile::exists(root + QStringLiteral("/xray.exe"))) {
        bool found = false;
        const QStringList entries = QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString &entry : entries) {
            const QString candidate = root + QLatin1Char('/') + entry;
            if (QFile::exists(candidate + QStringLiteral("/xray.exe"))) {
                root = candidate;
                found = true;
                break;
            }
        }
        if (!found) {
            fail(QStringLiteral("解压出来的包里没有 xray.exe"));
            return;
        }
    }

    const QStringList files = {QStringLiteral("xray.exe"), QStringLiteral("geoip.dat"),
                               QStringLiteral("geosite.dat"), QStringLiteral("wintun.dll")};
    for (const QString &name : files) {
        const QString source = root + QLatin1Char('/') + name;
        if (!QFile::exists(source)) {
            continue;
        }
        const QString target = m_targetDir + QLatin1Char('/') + name;
        QFile::remove(target);
        if (!QFile::copy(source, target)) {
            fail(QStringLiteral("覆盖 %1 失败，内核可能仍在运行或文件被占用").arg(name));
            return;
        }
    }

    QDir(m_extractDir).removeRecursively();
    m_busy = false;
    emit installed(tag);
}
