#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QNetworkAccessManager;
class QNetworkReply;
class QProcess;

/// Xray 内核的在线检查与更新。
///
/// 三件事：查最新版本号、下载对应架构的 zip、解压并覆盖到内核目录。
/// 覆盖前由调用方负责停掉内核——Windows 上正在执行的 exe 是替换不掉的。
class XrayUpdater : public QObject
{
    Q_OBJECT

public:
    explicit XrayUpdater(QObject *parent = nullptr);

    /// 当前架构对应的官方发行包名，例如 Xray-windows-64.zip。
    static QString assetNameForArch();
    /// 临时下载/解压目录。
    static QString workDir();

    /// 查询 GitHub 最新 release（直连，不走本地代理）。
    void checkLatest();
    /// 下载并覆盖到 targetDir（内核目录）。
    void install(const QString &downloadUrl, const QString &targetDir, const QString &tag);

    bool busy() const { return m_busy; }

signals:
    void latestRelease(const QString &tag, const QString &assetName, const QString &url);
    void progress(qint64 received, qint64 total);
    void installed(const QString &tag);
    void failed(const QString &message);

private:
    void handleCheck(QNetworkReply *reply);
    void handleDownload(QNetworkReply *reply);
    void extractArchive(const QString &zipPath, const QString &tag);
    void runExtractor(const QString &program, const QStringList &arguments, bool fallback);
    void copyInto(const QString &sourceDir, const QString &tag);
    void fail(const QString &message);

    QNetworkAccessManager *m_network = nullptr;
    bool m_busy = false;
    QString m_pendingTag;
    QString m_pendingUrl;
    QString m_targetDir;
    QString m_zipPath;
    QString m_extractDir;
    bool m_extractFallbackTried = false;
};

/// 比较 "26.11.9" 与 "v26.11.9" 这类版本号，返回 <0 / 0 / >0。
int compareXrayVersion(const QString &left, const QString &right);
