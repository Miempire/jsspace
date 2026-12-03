#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include "proxy_node.h"

/// 节点、订阅与设置的持久化层。
///
/// 全部内容保存在 %AppData%/JSSpace/JSSpace/proxy/profiles.json 里，
/// 单个文件方便备份、迁移，也避免把敏感信息散落在注册表。
class ProxyStore : public QObject
{
    Q_OBJECT

public:
    explicit ProxyStore(QObject *parent = nullptr);

    static QString filePath();

    void load();
    void save() const;

    const QList<ProxyNode> &nodes() const { return m_nodes; }
    const QList<ProxySubscription> &subscriptions() const { return m_subscriptions; }
    const ProxySettings &settings() const { return m_settings; }

    void setSettings(const ProxySettings &settings);
    void setNodes(const QList<ProxyNode> &nodes);
    void setSubscriptions(const QList<ProxySubscription> &subscriptions);

    /// 按 id 添加或更新，返回节点在列表中的下标。
    int upsertNode(const ProxyNode &node);
    void removeNode(const QString &id);
    ProxyNode nodeById(const QString &id) const;
    ProxyNode activeNode() const;
    bool setActiveNode(const QString &id);

    /// 只更新内存里的延迟值：不落盘、不发 nodesChanged。
    /// 测速每隔几十毫秒就有一个结果，落盘和整表重建会把界面拖死。
    void setNodeLatency(const QString &id, qint64 milliseconds);

    int upsertSubscription(const ProxySubscription &subscription);
    void removeSubscription(const QString &id);
    ProxySubscription subscriptionById(const QString &id) const;

    /// 用新拉取到的节点替换某个订阅下的旧节点，尽量保留当前选中项。
    int replaceSubscriptionNodes(const QString &subscriptionId, const QList<ProxyNode> &nodes);
    int nodeCountForSubscription(const QString &subscriptionId) const;

signals:
    void nodesChanged();
    void subscriptionsChanged();
    void settingsChanged();

private:
    QList<ProxyNode> m_nodes;
    QList<ProxySubscription> m_subscriptions;
    ProxySettings m_settings;
    bool m_loaded = false;
};
