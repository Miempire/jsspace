#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

/// 从 GitHub Releases 检查并下载 Windows 安装包。
///
/// 只访问公开的 GitHub REST API（/repos/<owner>/<repo>/releases/latest），
/// 下载完成后由调用方决定是否运行安装程序。
class Updater : public QObject
{
    Q_OBJECT

public:
    explicit Updater(const QString &currentVersion, QObject *parent = nullptr);
    ~Updater() override;

    /// 检查 latest release；结果通过 checkFinished 返回。
    void checkForUpdates();
    /// 下载安装包；结果通过 downloadFinished 返回。
    void download(const QUrl &url, qint64 expectedSize = 0);
    void cancelDownload();
    bool isDownloading() const;

signals:
    /// ok=false 时 error 说明失败原因；available 表示存在比当前更新的版本。
    void checkFinished(bool ok, bool available, const QString &version,
                       const QString &notes, const QUrl &downloadUrl,
                       const QUrl &releaseUrl, qint64 size, const QString &error);
    void downloadProgress(qint64 received, qint64 total);
    void downloadFinished(bool ok, const QString &path, const QString &error);

private:
    void applySystemProxy(const QUrl &url);
    void handleCheckReply(QNetworkReply *reply);

    QString m_currentVersion;
    QNetworkAccessManager *m_network = nullptr;

    QNetworkReply *m_checkReply = nullptr;

    QNetworkReply *m_downloadReply = nullptr;
    QFile *m_downloadFile = nullptr;
    QString m_downloadPath;
    qint64 m_expectedSize = 0;
};
