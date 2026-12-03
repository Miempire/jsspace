#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

class QNetworkAccessManager;

/// 订阅拉取。每次请求使用独立的 QNetworkAccessManager，
/// 这样「走本地代理」与「直连」可以同时存在，互不干扰。
class SubscriptionFetcher : public QObject
{
    Q_OBJECT

public:
    explicit SubscriptionFetcher(QObject *parent = nullptr);

    /// proxyPort > 0 时经 127.0.0.1:proxyPort 的 HTTP 代理请求，否则直连。
    void fetch(const QString &subscriptionId, const QString &url, int proxyPort);

signals:
    void finished(const QString &subscriptionId, const QByteArray &payload,
                  const QByteArray &userInfo);
    void failed(const QString &subscriptionId, const QString &message);
};
