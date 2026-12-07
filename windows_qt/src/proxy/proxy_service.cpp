#include "proxy_service.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <functional>
#include <utility>

#include "proxy_link.h"
#include "system_proxy.h"
#include "xray_updater.h"

namespace {

/// 同时进行的测速连接数。太多会把 DNS 线程池和路由表挤爆，太少又慢。
constexpr int kLatencyParallel = 8;
/// 单次测速的总超时（含 DNS 解析）。
constexpr int kLatencyTimeoutMs = 6000;

/// 一次 TCP 握手测速。
///
/// 两个关键点：
///  1. 必须 `NoProxy` —— QTcpSocket 默认用 DefaultProxy，会走
///     QNetworkProxy::setApplicationProxy() 设的本地代理，等于让节点
///     「经自己」连自己，既不准又容易挂住；
///  2. 全程异步 + 看门狗定时器，永远不阻塞界面线程。
class LatencyProbe : public QObject
{
public:
    LatencyProbe(QString nodeId, QString host, quint16 port, QObject *parent)
        : QObject(parent)
        , m_nodeId(std::move(nodeId))
        , m_host(std::move(host))
        , m_port(port)
    {
    }

    void start(int timeoutMs, std::function<void(const QString &, qint64)> onFinished)
    {
        m_onFinished = std::move(onFinished);
        m_clock.start();

        m_watchdog = new QTimer(this);
        m_watchdog->setSingleShot(true);
        connect(m_watchdog, &QTimer::timeout, this, [this]() { complete(-1); });
        m_watchdog->start(timeoutMs);

        m_socket = new QTcpSocket(this);
        m_socket->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        connect(m_socket, &QTcpSocket::connected, this,
                [this]() { complete(m_clock.elapsed()); });
        connect(m_socket, &QTcpSocket::errorOccurred, this,
                [this](QAbstractSocket::SocketError) { complete(-1); });
        m_socket->connectToHost(m_host, m_port);
    }

private:
    void complete(qint64 milliseconds)
    {
        if (m_finished) {
            return;
        }
        m_finished = true;
        if (m_watchdog) {
            m_watchdog->stop();
            m_watchdog->disconnect(this);
        }
        if (m_socket) {
            m_socket->disconnect(this);
            m_socket->abort();
            m_socket->deleteLater();
            m_socket = nullptr;
        }
        // 先取出回调再 deleteLater，避免回调里再碰这个对象。
        auto callback = std::move(m_onFinished);
        m_onFinished = nullptr;
        const QString nodeId = m_nodeId;
        deleteLater();
        if (callback) {
            callback(nodeId, milliseconds);
        }
    }

    QString m_nodeId;
    QString m_host;
    quint16 m_port = 0;
    QElapsedTimer m_clock;
    QTimer *m_watchdog = nullptr;
    QTcpSocket *m_socket = nullptr;
    bool m_finished = false;
    std::function<void(const QString &, qint64)> m_onFinished;
};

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

bool ProxyService::coreUpdateBusy() const
{
    return m_updater && m_updater->busy();
}

void ProxyService::checkCoreUpdate()
{
    if (!m_updater) {
        return;
    }
    if (m_updater->busy()) {
        return;
    }
    logEvent(QStringLiteral("正在检查 Xray 内核更新…"));
    m_updater->checkLatest();
}

void ProxyService::installCoreUpdate()
{
    if (!m_updater || m_pendingUpdateUrl.isEmpty()) {
        emit coreUpdateFailed(QStringLiteral("还没有可用的更新，请先点「检查更新」"));
        return;
    }
    if (m_updater->busy()) {
        return;
    }
    const QString dir = XrayCore::resolveCoreDir();
    if (dir.isEmpty()) {
        emit coreUpdateFailed(QStringLiteral("找不到内核目录，无法更新"));
        return;
    }

    // 正在执行的 xray.exe 无法覆盖，先停内核再替换；系统代理保持指向本地端口，
    // 换完之后立刻重新拉起，用户几乎无感。
    m_restartAfterUpdate = m_core.isRunning();
    if (m_restartAfterUpdate) {
        m_core.stop();
        emit stateChanged(false);
        logEvent(QStringLiteral("已暂停内核，准备替换文件"));
    }
    logEvent(QStringLiteral("正在下载内核 %1…").arg(m_pendingUpdateTag));
    m_updater->install(m_pendingUpdateUrl, dir, m_pendingUpdateTag);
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
    // access 日志单独解析成「谁访问了哪里、走了哪条出站」，供连接页展示。
    connect(&m_core, &XrayCore::logLine, this, [this](const QString &line) {
        XrayAccessEvent event;
        if (!parseXrayAccessLine(line, &event)) {
            return;
        }
        m_accessHistory.append(event);
        while (m_accessHistory.size() > 400) {
            m_accessHistory.removeFirst();
        }
        emit accessEvent(event);
    });
    connect(&m_core, &XrayCore::failed, this, [this](const QString &message) {
        fail(message);
    });
    connect(&m_core, &XrayCore::stopped, this, &ProxyService::handleCoreStopped);

    // ---- 内核更新 ----
    m_updater = new XrayUpdater(this);
    connect(m_updater, &XrayUpdater::latestRelease, this,
            [this](const QString &tag, const QString &assetName, const QString &url) {
                const QString current = coreVersion();
                const QString currentNumber = current.split(QLatin1Char(' ')).value(0);
                m_pendingUpdateUrl = url;
                m_pendingUpdateTag = tag;
                const bool hasUpdate = compareXrayVersion(currentNumber, tag) < 0;
                logEvent(QStringLiteral("内核检查：本地 %1，最新 %2%3")
                             .arg(currentNumber.isEmpty() ? QStringLiteral("未知") : currentNumber,
                                  tag,
                                  hasUpdate ? QStringLiteral("，可更新")
                                            : QStringLiteral("，已是最新")));
                emit coreUpdateChecked(hasUpdate, currentNumber, tag, assetName);
            });
    connect(m_updater, &XrayUpdater::progress, this, &ProxyService::coreUpdateProgress);
    connect(m_updater, &XrayUpdater::failed, this, [this](const QString &message) {
        logEvent(QStringLiteral("内核更新失败：%1").arg(message));
        emit coreUpdateFailed(message);
        if (m_restartAfterUpdate) {
            m_restartAfterUpdate = false;
            QString error;
            if (!start(&error)) {
                emit errorOccurred(error);
            }
        }
    });
    connect(m_updater, &XrayUpdater::installed, this, [this](const QString &tag) {
        m_core.clearVersionCache();
        m_pendingUpdateUrl.clear();
        m_pendingUpdateTag.clear();
        logEvent(QStringLiteral("内核已更新到 %1").arg(tag));
        emit coreUpdateInstalled(tag);
        if (m_restartAfterUpdate) {
            m_restartAfterUpdate = false;
            QString error;
            if (!start(&error)) {
                emit errorOccurred(error);
            }
        }
    });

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
    // 只探测一次版本，避免启动阶段重复拉起内核做 version 检查。
    const QString coreVer = coreVersion();
    logEvent(QStringLiteral("代理服务就绪 · 内核 %1 · 节点 %2 个 · 本地端口 %3")
                 .arg(coreVer.isEmpty() ? QStringLiteral("未知") : coreVer)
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
        // 系统代理的绕过列表里也带上客户端站点，浏览器层就不把它送进隧道。
        QString bypass = settings.bypassList;
        if (settings.bypassClientSite) {
            if (!bypass.isEmpty() && !bypass.endsWith(QLatin1Char(';'))) {
                bypass.append(QLatin1Char(';'));
            }
            bypass.append(QStringLiteral("jsspace.xyz;*.jsspace.xyz"));
        }
        QString systemError;
        if (SystemProxy::enable(QStringLiteral("127.0.0.1"), httpPort, bypass, &systemError)) {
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
    enqueueLatency(nodeId);
}

void ProxyService::testLatencyAll()
{
    const QList<ProxyNode> nodes = m_store.nodes();
    for (const ProxyNode &node : nodes) {
        enqueueLatency(node.id);
    }
}

void ProxyService::enqueueLatency(const QString &nodeId)
{
    const ProxyNode node = m_store.nodeById(nodeId);
    if (!node.isValid()) {
        return;
    }
    // 已经在队列或进行中的不重复排队，避免连点按钮把队列灌爆。
    if (m_latencyPending.contains(nodeId)) {
        return;
    }
    m_latencyPending.insert(nodeId);
    m_latencyQueue.enqueue(nodeId);
    ++m_latencyRemaining;
    pumpLatency();
}

void ProxyService::pumpLatency()
{
    while (m_latencyActive < kLatencyParallel && !m_latencyQueue.isEmpty()) {
        const QString nodeId = m_latencyQueue.dequeue();
        const ProxyNode node = m_store.nodeById(nodeId);
        if (!node.isValid()) {
            m_latencyPending.remove(nodeId);
            if (m_latencyRemaining > 0) {
                --m_latencyRemaining;
            }
            continue;
        }
        ++m_latencyActive;
        auto *probe = new LatencyProbe(nodeId, node.address,
                                       static_cast<quint16>(node.port), this);
        probe->start(kLatencyTimeoutMs,
                     [this](const QString &id, qint64 milliseconds) {
                         finishLatency(id, milliseconds);
                     });
    }
}

void ProxyService::finishLatency(const QString &nodeId, qint64 milliseconds)
{
    if (m_latencyActive > 0) {
        --m_latencyActive;
    }
    m_latencyPending.remove(nodeId);
    if (m_latencyRemaining > 0) {
        --m_latencyRemaining;
    }

    // 只改内存、不落盘、不发 nodesChanged：避免每个结果都重写
    // profiles.json 并整表重建，正是之前「测速卡死」的另一半原因。
    m_store.setNodeLatency(nodeId, milliseconds);
    emit latencyMeasured(nodeId, milliseconds);

    // 有空位就继续下一个。
    pumpLatency();

    if (m_latencyRemaining == 0 && m_latencyActive == 0 && m_latencyQueue.isEmpty()) {
        emit latencyBatchFinished();
    }
}
