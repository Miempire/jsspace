#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVector>

class QFile;
class QNetworkReply;

/// 抗丢包的下载任务：Range 可用时多连接分块并发，任一分段中断只从断点重试。
/// 用于替代 CEF 自带的单连接下载。
class ResumableDownload : public QObject
{
    Q_OBJECT

public:
    explicit ResumableDownload(QObject *parent = nullptr);

    /// 开始下载；cookie 为网页会话 Cookie 头，可为空。
    void start(const QUrl &url, const QString &path, const QString &cookie);

signals:
    void progress(qint64 received, qint64 total);
    void finished(const QString &path);
    void failed(const QString &reason);

private:
    void handleProbe();
    void startSegments();
    void startSegment(int index);
    void startPlain();
    void switchToPlain();
    void retrySegmentLater(int index);
    void retryPlainLater();
    void finishOk();
    void fail(const QString &reason);
    void cleanupProbe();
    qint64 receivedBytes() const;

    static constexpr qint64 kMinSegment = 8LL * 1024 * 1024;
    static constexpr int kMaxSegments = 4;
    static constexpr int kMaxRetries = 6;

    QNetworkAccessManager m_net;
    QUrl m_url;
    QString m_path;
    QByteArray m_cookie;
    QNetworkReply *m_probe = nullptr;
    bool m_probeHandled = false;
    QFile *m_file = nullptr;

    QVector<QNetworkReply *> m_replies;
    QVector<qint64> m_starts;
    QVector<qint64> m_positions;
    QVector<qint64> m_ends;
    QVector<int> m_attempts;
    QVector<bool> m_done;

    qint64 m_total = -1;
    bool m_ranged = false;
    bool m_finished = false;
    int m_plainAttempts = 0;
};
