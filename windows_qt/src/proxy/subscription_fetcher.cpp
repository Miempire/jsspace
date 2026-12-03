#include "subscription_fetcher.h"

#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

SubscriptionFetcher::SubscriptionFetcher(QObject *parent)
    : QObject(parent)
{
}

void SubscriptionFetcher::fetch(const QString &subscriptionId, const QString &url, int proxyPort)
{
    const QUrl target(url.trimmed());
    if (!target.isValid() || target.host().isEmpty()) {
        emit failed(subscriptionId, QStringLiteral("订阅地址无效：%1").arg(url));
        return;
    }
    if (target.scheme() != QStringLiteral("http")
        && target.scheme() != QStringLiteral("https")) {
        emit failed(subscriptionId, QStringLiteral("订阅地址必须以 http:// 或 https:// 开头"));
        return;
    }

    auto *manager = new QNetworkAccessManager(this);
    if (proxyPort > 0) {
        manager->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"),
                                        static_cast<quint16>(proxyPort)));
    } else {
        manager->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    }

    QNetworkRequest request(target);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(20000);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("JSSpace/1.1.15.1 (Windows) Xray/26"));
    request.setRawHeader("Accept", "*/*");

    QNetworkReply *reply = manager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, manager, subscriptionId]() {
        const QByteArray payload = reply->readAll();
        const QByteArray userInfo = reply->rawHeader("subscription-userinfo");
        const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError error = reply->error();
        const QString errorText = reply->errorString();
        reply->deleteLater();
        manager->deleteLater();

        if (error != QNetworkReply::NoError) {
            emit failed(subscriptionId, QStringLiteral("网络请求失败：%1").arg(errorText));
            return;
        }
        if (status >= 400) {
            emit failed(subscriptionId, QStringLiteral("服务器返回 HTTP %1").arg(status));
            return;
        }
        if (payload.isEmpty()) {
            emit failed(subscriptionId, QStringLiteral("订阅内容为空"));
            return;
        }
        emit finished(subscriptionId, payload, userInfo);
    });

    // 兜底：极少数情况下 finished 不会触发（连接被中间设备重置），
    // 用单次定时器保证管理器一定会被回收。
    QTimer::singleShot(25000, manager, [manager]() { manager->deleteLater(); });
}
