#pragma once

#include <QObject>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QStringList>

#include "proxy_node.h"
#include "proxy_store.h"
#include "subscription_fetcher.h"
#include "xray_core.h"
#include "xray_log.h"

class QTcpSocket;
class QTimer;
class XrayUpdater;

/// 代理功能的总入口。
///
/// 职责：把「配置存储 / 内核进程 / Windows 系统代理 / 订阅拉取」粘在一起，
/// 对外只暴露用户真正关心的动作（启动、停止、切节点、更新订阅、测速）。
class ProxyService : public QObject
{
    Q_OBJECT

public:
    explicit ProxyService(QObject *parent = nullptr);
    ~ProxyService() override;

    ProxyStore *store() { return &m_store; }

    /// 载入配置，并按设置决定是否自动启动内核 / 自动更新订阅。
    void initialize();

    bool isRunning() const { return m_core.isRunning(); }
    bool systemProxyActive() const { return m_systemProxyActive; }
    QString lastError() const { return m_lastError; }
    QStringList logHistory() const { return m_log; }
    /// 最近的访问记录（「连接」页用，像 v2rayN 那样逐条展示）。
    QList<XrayAccessEvent> accessHistory() const { return m_accessHistory; }
    QString coreVersion();

    // ---- 内核更新 ----
    void checkCoreUpdate();
    void installCoreUpdate();
    bool coreUpdateBusy() const;

    /// 启动内核；成功后按设置同步系统代理与客户端自身代理。
    bool start(QString *error = nullptr);
    /// 重启内核（切换节点或修改端口后调用）。
    bool restart(QString *error = nullptr);
    void stop();
    /// 程序退出前的收尾：还原系统代理并停止内核。
    void shutdown();

    bool setActiveNode(const QString &id, QString *error = nullptr);
    /// 设置变化后重新应用；内核在跑时直接重启。
    void applySettings();

    // ---- 订阅 ----
    void updateSubscription(const QString &subscriptionId);
    void updateAllSubscriptions();
    bool subscriptionBusy(const QString &subscriptionId) const
    {
        return m_inFlight.contains(subscriptionId);
    }

    // ---- 测速 ----
    /// 加入测速队列：并发上限内立即开始，其余排队，界面线程始终不被阻塞。
    void testLatency(const QString &nodeId);
    void testLatencyAll();
    bool latencyBusy() const { return m_latencyActive > 0 || !m_latencyQueue.isEmpty(); }

    /// 端口是否可用（用于启动前检查，避免内核因端口占用直接退出）。
    static bool portAvailable(int port);

signals:
    void stateChanged(bool running);
    void systemProxyChanged(bool enabled);
    void activeNodeChanged(const QString &id);
    void logLine(const QString &line);
    void errorOccurred(const QString &message);
    /// 适合显示在托盘气泡或状态栏的轻量提示。
    void notice(const QString &message);
    void subscriptionFinished(const QString &subscriptionId, bool ok, const QString &message);
    void latencyMeasured(const QString &nodeId, qint64 milliseconds);
    /// 一批测速全部结束（用于恢复按钮状态）。
    void latencyBatchFinished();
    /// 内核 access 日志解析出来的一条访问记录。
    void accessEvent(const XrayAccessEvent &event);

    // ---- 内核更新 ----
    void coreUpdateChecked(bool hasUpdate, const QString &current, const QString &latest,
                           const QString &assetName);
    void coreUpdateProgress(qint64 received, qint64 total);
    void coreUpdateInstalled(const QString &version);
    void coreUpdateFailed(const QString &message);

private:
    void applyApplicationProxy(bool on);
    void handleCoreStopped(int exitCode, const QString &reason);
    void checkAutoUpdate();
    void appendLog(const QString &line);
    /// 带时间戳的事件日志：既进历史记录也实时推给界面。
    void logEvent(const QString &message);
    void fail(const QString &message);
    void handleSubscriptionPayload(const QString &subscriptionId, const QByteArray &payload,
                                   const QByteArray &userInfo);

    // 测速队列
    void enqueueLatency(const QString &nodeId);
    void pumpLatency();
    void finishLatency(const QString &nodeId, qint64 milliseconds);

    ProxyStore m_store;
    XrayCore m_core;
    SubscriptionFetcher m_fetcher;
    XrayUpdater *m_updater = nullptr;
    QTimer *m_updateTimer = nullptr;
    QStringList m_log;
    QList<XrayAccessEvent> m_accessHistory;
    QString m_pendingUpdateUrl;
    QString m_pendingUpdateTag;
    bool m_restartAfterUpdate = false;
    QSet<QString> m_inFlight;
    QSet<QString> m_directRetry;
    QQueue<QString> m_latencyQueue;
    QSet<QString> m_latencyPending;
    int m_latencyActive = 0;
    int m_latencyRemaining = 0;
    bool m_systemProxyActive = false;
    bool m_initialized = false;
    QString m_lastError;
};
