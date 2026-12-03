#include "proxy_service.h"

#include <QDateTime>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <functional>

#include "proxy_link.h"
#include "system_proxy.h"

namespace {

/// 解析订阅响应头里的 subscription-userinfo：upload=..; download=..; total=..; expire=..
void parseUserInfo(const QByteArray &header, ProxySubscription *subscription)
{
    if (!subscription || header.isEmpty()) {
        return;
    }
    const QString text = QString::fromLatin1(header);
    const QStringList parts = text.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const int equal = part.indexOf(QLatin1Char('='));
        if (equal <= 0) {
            continue;
        }
        const QString key = part.left(equal).trimmed().toLower();
        const qint64 value = part.mid(equal + 1).trimmed().toLongLong();
        if (key == QStringLiteral("upload")) {
            subscription->upload = value;
        } else if (key == QStringLiteral("download")) {
            subscription->download = value;
        } else if (key == QStringLiteral("total")) {
            subscription->total = value;
        } else if (key == QStringLiteral("expire")) {
            subscription->expire = value;
        }
    }
}

} // namespace

ProxyService::ProxyService(QObject *parent)
    : QObject(parent)
{
}

ProxyService::~ProxyService()
{
    if (m_core.isRunning()) {
        m_core.stop();
    }
    if (m_systemProxyActive) {
        SystemProxy::restore();
    }
}

QString ProxyService::coreVersion()
{
    return m_core.versionText();
}

void ProxyService::initialize()
{
    if (m_initialized) {
        return;
    }
    m_initialized = true;

    m_store.load();

    // 上次可能没正常退出，系统代理仍指向已经不存在的本地端口，
    // 先还原成「启用代理之前」的状态，避免用户开机后整机断网。
    // 快照存在就说明是上次运行写的，无论当前是否开启都还原一次（还原后会清掉快照）。
    if (SystemProxy::hasSnapshot()) {
        SystemProxy::restore();
    }

    connect(&m_core, &XrayCore::logLine, this, &ProxyService::appendLog);
    connect(&m_core, &XrayCore::logLine, this, &ProxyService::logLine);
    connect(&m_core, &XrayCore::failed, this, [this](const QString &message) {
        fail(message);
    });
    connect(&m_core, &XrayCore::stopped, this, &ProxyService::handleCoreStopped);

    connect(&m_fetcher, &SubscriptionFetcher::finished, this,
            [this](const QString &id, const QByteArray &payload, const QByteArray &userInfo) {
                handleSubscriptionPayload(id, payload, userInfo);
            });
    connect(&m_fetcher, &SubscriptionFetcher::failed, this,
            [this](const QString &id, const QString &message) {
                // 走代理失败时再直连重试一次，避免节点不可用导致订阅永远更新不了。
                if (m_store.settings().subscriptionViaProxy && isRunning()
                    && !m_directRetry.contains(id)) {
                    const ProxySubscription subscription = m_store.subscriptionById(id);
                    if (!subscription.url.isEmpty()) {
                        m_directRetry.insert(id);
                        m_fetcher.fetch(id, subscription.url, 0);
                        return;
                    }
                }
                m_directRetry.remove(id);
                m_inFlight.remove(id);
                ProxySubscription subscription = m_store.subscriptionById(id);
                if (!subscription.id.isEmpty()) {
                    subscription.lastStatus = message;
                    m_store.upsertSubscription(subscription);
                }
                logEvent(QStringLiteral("订阅更新失败：%1").arg(message));
                emit subscriptionFinished(id, false, message);
            });

    m_updateTimer = new QTimer(this);
    m_updateTimer->setInterval(60 * 1000);
    connect(m_updateTimer, &QTimer::timeout, this, &ProxyService::checkAutoUpdate);
    m_updateTimer->start();

    const ProxySettings settings = m_store.settings();
    logEvent(QStringLiteral("代理服务就绪 · 内核 %1 · 节点 %2 个 · 本地端口 %3")
                 .arg(coreVersion().isEmpty() ? QStringLiteral("未知") : coreVersion())
                 .arg(m_store.nodes().size())
                 .arg(settings.httpListenPort()));
    if (settings.autoStart && m_store.activeNode().isValid()) {
        QString error;
        if (!start(&error)) {
            emit errorOccurred(error);
        }
    }
    if (settings.autoUpdateSubscriptions && !m_store.subscriptions().isEmpty()) {
        QTimer::singleShot(4000, this, [this]() { updateAllSubscriptions(); });
    }
}

bool ProxyService::portAvailable(int port)
{
    if (port <= 0 || port > 65535) {
        return false;
    }
    QTcpServer server;
    const bool ok = server.listen(QHostAddress::LocalHost, static_cast<quint16>(port));
    server.close();
    return ok;
}

void ProxyService::appendLog(const QString &line)
{
    m_log.append(line);
    while (m_log.size() > 600) {
        m_log.removeFirst();
    }
}

void ProxyService::logEvent(const QString &message)
{
    const QString line = QStringLiteral("[%1] %2")
                             .arg(QDateTime::currentDateTime().toString(
                                      QStringLiteral("HH:mm:ss")),
                                  message);
    appendLog(line);
    emit logLine(line);
}

void ProxyService::fail(const QString &message)
{
    m_lastError = message;
    logEvent(QStringLiteral("错误：%1").arg(message));
    emit errorOccurred(message);
}

void ProxyService::applyApplicationProxy(bool on)
{
    if (on && isRunning()) {
        const int port = m_store.settings().httpListenPort();
        QNetworkProxy proxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"),
                            static_cast<quint16>(port));
        QNetworkProxy::setApplicationProxy(proxy);
    } else {
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    }
}

bool ProxyService::start(QString *error)
{
    m_lastError.clear();
    if (error) {
        error->clear();
    }
    if (isRunning()) {
        return true;
    }

    const ProxyNode node = m_store.activeNode();
    if (!node.isValid()) {
        const QString message = QStringLiteral("还没有可用的节点，请先导入节点或添加订阅");
        fail(message);
        if (error) {
            *error = message;
        }
        return false;
    }

    const ProxySettings settings = m_store.settings();
    const int httpPort = settings.httpListenPort();
    const int socksPort = settings.socksListenPort();
    for (int port : {httpPort, socksPort}) {
        if (port <= 0 || port > 65535) {
            const QString message = QStringLiteral("本地端口 %1 不合法").arg(port);
            fail(message);
            if (error) {
                *error = message;
            }
            return false;
        }
        if (!portAvailable(port)) {
            const QString message =
                QStringLiteral("端口 %1 已被占用，请换一个端口或关闭占用它的程序").arg(port);
            fail(message);
            if (error) {
                *error = message;
            }
            return false;
        }
    }

    QString coreError;
    if (!m_core.start(node, settings, &coreError)) {
        fail(coreError);
        if (error) {
            *error = coreError;
        }
        return false;
    }

    if (settings.enableSystemProxy) {
        QString systemError;
        if (SystemProxy::enable(QStringLiteral("127.0.0.1"), httpPort, settings.bypassList,
                                &systemError)) {
            m_systemProxyActive = true;
            logEvent(QStringLiteral("已设置 Windows 系统代理 → 127.0.0.1:%1").arg(httpPort));
            emit systemProxyChanged(true);
        } else {
            logEvent(QStringLiteral("系统代理设置失败：%1").arg(systemError));
            emit errorOccurred(systemError);
        }
    }
    applyApplicationProxy(settings.appProxy);

    logEvent(QStringLiteral("内核已启动 · %1（%2）· 本地端口 %3%4")
                 .arg(node.name, node.protocolLabel())
                 .arg(httpPort)
                 .arg(settings.mixedMode ? QStringLiteral("（HTTP+SOCKS 混合）")
                                         : QStringLiteral("（HTTP）")));

    emit stateChanged(true);
    emit activeNodeChanged(node.id);
    emit notice(QStringLiteral("代理已启动：%1").arg(node.name));
    return true;
}

bool ProxyService::restart(QString *error)
{
    const bool wasRunning = isRunning();
    const bool keepSystemProxy = m_systemProxyActive;
    m_core.stop();
    m_systemProxyActive = false;
    if (!wasRunning) {
        return start(error);
    }
    QString startError;
    if (start(&startError)) {
        return true;
    }
    // 重启失败时不能把系统代理留在指向死端口的状态，否则整机断网。
    if (keepSystemProxy) {
        SystemProxy::restore();
    }
    if (error) {
        *error = startError;
    }
    return false;
}

void ProxyService::stop()
{
    m_core.stop();
    if (m_systemProxyActive) {
        SystemProxy::restore();
        m_systemProxyActive = false;
        logEvent(QStringLiteral("已还原 Windows 系统代理"));
        emit systemProxyChanged(false);
    }
    applyApplicationProxy(false);
    logEvent(QStringLiteral("代理已停止"));
    emit stateChanged(false);
    emit notice(QStringLiteral("代理已停止"));
}

void ProxyService::shutdown()
{
    m_core.stop();
    if (m_systemProxyActive || SystemProxy::hasSnapshot()) {
        if (m_store.settings().restoreOnExit) {
            SystemProxy::restore();
        } else if (m_systemProxyActive) {
            SystemProxy::disable();
        }
        m_systemProxyActive = false;
    }
    applyApplicationProxy(false);
}

void ProxyService::handleCoreStopped(int exitCode, const QString &reason)
{
    // 内核非正常退出：系统代理必须收回，否则整机断网。
    if (m_systemProxyActive) {
        SystemProxy::restore();
        m_systemProxyActive = false;
        logEvent(QStringLiteral("已还原 Windows 系统代理"));
        emit systemProxyChanged(false);
    }
    applyApplicationProxy(false);
    emit stateChanged(false);
    if (exitCode != 0) {
        fail(QStringLiteral("%1，请查看日志").arg(reason));
    } else {
        logEvent(reason);
        emit notice(reason);
    }
}

bool ProxyService::setActiveNode(const QString &id, QString *error)
{
    if (!m_store.setActiveNode(id)) {
        if (error) {
            *error = QStringLiteral("节点不存在");
        }
        return false;
    }
    const ProxyNode node = m_store.activeNode();
    logEvent(QStringLiteral("切换节点 → %1（%2）").arg(node.name, node.endpoint()));
    emit activeNodeChanged(id);
    if (isRunning()) {
        return restart(error);
    }
    return true;
}

void ProxyService::applySettings()
{
    if (isRunning()) {
        QString error;
        if (!restart(&error)) {
            emit errorOccurred(error);
        }
    }
}

void ProxyService::updateSubscription(const QString &subscriptionId)
{
    const ProxySubscription subscription = m_store.subscriptionById(subscriptionId);
    if (subscription.url.isEmpty()) {
        return;
    }
    if (m_inFlight.contains(subscriptionId)) {
        return;
    }
    int proxyPort = 0;
    if (m_store.settings().subscriptionViaProxy && isRunning()) {
        proxyPort = m_store.settings().httpListenPort();
    }
    m_inFlight.insert(subscriptionId);
    m_directRetry.remove(subscriptionId);
    logEvent(QStringLiteral("正在更新订阅：%1")
                 .arg(subscription.name.isEmpty() ? subscription.url : subscription.name));
    m_fetcher.fetch(subscriptionId, subscription.url, proxyPort);
}

void ProxyService::updateAllSubscriptions()
{
    const QList<ProxySubscription> subscriptions = m_store.subscriptions();
    for (const ProxySubscription &subscription : subscriptions) {
        if (!subscription.enabled) {
            continue;
        }
        updateSubscription(subscription.id);
    }
}

void ProxyService::handleSubscriptionPayload(const QString &subscriptionId,
                                             const QByteArray &payload,
                                             const QByteArray &userInfo)
{
    m_inFlight.remove(subscriptionId);
    m_directRetry.remove(subscriptionId);

    ProxySubscription subscription = m_store.subscriptionById(subscriptionId);
    if (subscription.id.isEmpty()) {
        return;
    }

    const ProxyParseResult result = parseSubscriptionPayload(payload);
    if (!result.ok()) {
        const QString message = result.errorSummary().isEmpty()
                                    ? QStringLiteral("订阅里没有解析出可用节点")
                                    : result.errorSummary();
        subscription.lastStatus = message;
        m_store.upsertSubscription(subscription);
        logEvent(QStringLiteral("订阅更新失败：%1").arg(message));
        emit subscriptionFinished(subscriptionId, false, message);
        return;
    }

    const int count = m_store.replaceSubscriptionNodes(subscriptionId, result.nodes);
    parseUserInfo(userInfo, &subscription);
    subscription.lastUpdate = QDateTime::currentMSecsSinceEpoch();
    subscription.lastStatus = QStringLiteral("成功更新 %1 个节点").arg(count);
    if (subscription.name.isEmpty()) {
        subscription.name = QStringLiteral("订阅 %1").arg(m_store.subscriptions().size());
    }
    m_store.upsertSubscription(subscription);
    logEvent(QStringLiteral("订阅已更新：%1 个节点（%2）")
                 .arg(count)
                 .arg(subscription.name.isEmpty() ? QStringLiteral("订阅") : subscription.name));
    emit subscriptionFinished(subscriptionId, true, subscription.lastStatus);
    emit notice(QStringLiteral("订阅已更新：%1 个节点").arg(count));
}

void ProxyService::checkAutoUpdate()
{
    const ProxySettings settings = m_store.settings();
    if (!settings.autoUpdateSubscriptions) {
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QList<ProxySubscription> subscriptions = m_store.subscriptions();
    for (const ProxySubscription &subscription : subscriptions) {
        if (!subscription.enabled || subscription.intervalHours <= 0) {
            continue;
        }
        if (m_inFlight.contains(subscription.id)) {
            continue;
        }
        const qint64 interval =
            static_cast<qint64>(subscription.intervalHours) * 3600LL * 1000LL;
        if (subscription.lastUpdate > 0 && now - subscription.lastUpdate < interval) {
            continue;
        }
        updateSubscription(subscription.id);
    }
}

void ProxyService::testLatency(const QString &nodeId)
{
    const ProxyNode node = m_store.nodeById(nodeId);
    if (!node.isValid()) {
        return;
    }

    auto *socket = new QTcpSocket(this);
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(5000);
    const qint64 start = QDateTime::currentMSecsSinceEpoch();

    // 用 std::function 保存回调：它可以在 const lambda 里被调用，
    // 也方便同时给 connected / error / timeout 三个信号使用。
    const std::function<void(bool)> finish = [this, socket, timer, nodeId, start](bool ok) {
        socket->disconnect(this);
        timer->disconnect(this);
        timer->stop();
        socket->abort();
        socket->deleteLater();
        timer->deleteLater();
        const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - start;
        const qint64 value = ok ? elapsed : -1;
        ProxyNode current = m_store.nodeById(nodeId);
        if (current.isValid()) {
            current.latencyMs = value;
            m_store.upsertNode(current);
        }
        emit latencyMeasured(nodeId, value);
    };

    connect(socket, &QTcpSocket::connected, this, [finish]() { finish(true); });
    connect(socket, &QTcpSocket::errorOccurred, this, [finish](QAbstractSocket::SocketError) {
        finish(false);
    });
    connect(timer, &QTimer::timeout, this, [finish]() { finish(false); });

    timer->start();
    socket->connectToHost(node.address, static_cast<quint16>(node.port));
}

void ProxyService::testLatencyAll()
{
    const QList<ProxyNode> nodes = m_store.nodes();
    for (const ProxyNode &node : nodes) {
        testLatency(node.id);
    }
}
