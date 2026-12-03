#include "proxy_store.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

ProxyStore::ProxyStore(QObject *parent)
    : QObject(parent)
{
    m_settings.bypassList = QStringLiteral(
        "<local>;localhost;127.*;10.*;172.16.*;172.17.*;172.18.*;172.19.*;"
        "172.2*;172.30.*;172.31.*;192.168.*;*.local");
    // 首次运行的 DNS 默认值：国内走明文公共 DNS，其它域名走 DoH。
    m_settings.dnsDomestic = QStringLiteral("223.5.5.5, 119.29.29.29");
    m_settings.dnsForeign =
        QStringLiteral("https://1.1.1.1/dns-query, https://dns.google/dns-query");
}

QString ProxyStore::filePath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                        + QStringLiteral("/proxy");
    QDir().mkpath(dir);
    return dir + QStringLiteral("/profiles.json");
}

void ProxyStore::load()
{
    m_nodes.clear();
    m_subscriptions.clear();
    m_loaded = true;

    QFile file(filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    file.close();
    if (!document.isObject()) {
        return;
    }
    const QJsonObject root = document.object();

    const QJsonArray nodes = root.value(QStringLiteral("nodes")).toArray();
    for (const QJsonValue &value : nodes) {
        const ProxyNode node = ProxyNode::fromJson(value.toObject());
        if (node.isValid()) {
            m_nodes.append(node);
        }
    }
    const QJsonArray subscriptions = root.value(QStringLiteral("subscriptions")).toArray();
    for (const QJsonValue &value : subscriptions) {
        const ProxySubscription subscription = ProxySubscription::fromJson(value.toObject());
        if (!subscription.url.isEmpty()) {
            m_subscriptions.append(subscription);
        }
    }
    if (root.contains(QStringLiteral("settings"))) {
        const ProxySettings loaded = ProxySettings::fromJson(root.value(QStringLiteral("settings")).toObject());
        const QString bypass = loaded.bypassList;
        m_settings = loaded;
        if (bypass.isEmpty()) {
            m_settings.bypassList = QStringLiteral(
                "<local>;localhost;127.*;10.*;172.16.*;172.17.*;172.18.*;172.19.*;"
                "172.2*;172.30.*;172.31.*;192.168.*;*.local");
        }
    }

    // 选中项失效时回退到第一个节点。
    if (!m_settings.activeNodeId.isEmpty() && !nodeById(m_settings.activeNodeId).isValid()) {
        m_settings.activeNodeId = m_nodes.isEmpty() ? QString() : m_nodes.first().id;
    }
    if (m_settings.activeNodeId.isEmpty() && !m_nodes.isEmpty()) {
        m_settings.activeNodeId = m_nodes.first().id;
    }
}

void ProxyStore::save() const
{
    QJsonArray nodes;
    for (const ProxyNode &node : m_nodes) {
        nodes.append(node.toJson());
    }
    QJsonArray subscriptions;
    for (const ProxySubscription &subscription : m_subscriptions) {
        subscriptions.append(subscription.toJson());
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("nodes"), nodes);
    root.insert(QStringLiteral("subscriptions"), subscriptions);
    root.insert(QStringLiteral("settings"), m_settings.toJson());

    // 用 QSaveFile 保证断电/崩溃时不会留下半截文件。
    QSaveFile file(filePath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.commit();
}

void ProxyStore::setSettings(const ProxySettings &settings)
{
    m_settings = settings;
    save();
    emit settingsChanged();
}

void ProxyStore::setNodes(const QList<ProxyNode> &nodes)
{
    m_nodes = nodes;
    save();
    emit nodesChanged();
}

void ProxyStore::setSubscriptions(const QList<ProxySubscription> &subscriptions)
{
    m_subscriptions = subscriptions;
    save();
    emit subscriptionsChanged();
}

int ProxyStore::upsertNode(const ProxyNode &node)
{
    for (int i = 0; i < m_nodes.size(); ++i) {
        if (m_nodes[i].id == node.id) {
            m_nodes[i] = node;
            save();
            emit nodesChanged();
            return i;
        }
    }
    m_nodes.append(node);
    if (m_settings.activeNodeId.isEmpty()) {
        m_settings.activeNodeId = node.id;
    }
    save();
    emit nodesChanged();
    return m_nodes.size() - 1;
}

void ProxyStore::removeNode(const QString &id)
{
    for (int i = m_nodes.size() - 1; i >= 0; --i) {
        if (m_nodes[i].id == id) {
            m_nodes.removeAt(i);
        }
    }
    if (m_settings.activeNodeId == id) {
        m_settings.activeNodeId = m_nodes.isEmpty() ? QString() : m_nodes.first().id;
    }
    save();
    emit nodesChanged();
}

ProxyNode ProxyStore::nodeById(const QString &id) const
{
    if (id.isEmpty()) {
        return ProxyNode();
    }
    for (const ProxyNode &node : m_nodes) {
        if (node.id == id) {
            return node;
        }
    }
    return ProxyNode();
}

ProxyNode ProxyStore::activeNode() const
{
    return nodeById(m_settings.activeNodeId);
}

void ProxyStore::setNodeLatency(const QString &id, qint64 milliseconds)
{
    for (ProxyNode &node : m_nodes) {
        if (node.id == id) {
            node.latencyMs = milliseconds;
            return;
        }
    }
}

bool ProxyStore::setActiveNode(const QString &id)
{
    if (id == m_settings.activeNodeId) {
        return true;
    }
    if (!nodeById(id).isValid()) {
        return false;
    }
    m_settings.activeNodeId = id;
    save();
    emit settingsChanged();
    return true;
}

int ProxyStore::upsertSubscription(const ProxySubscription &subscription)
{
    for (int i = 0; i < m_subscriptions.size(); ++i) {
        if (m_subscriptions[i].id == subscription.id) {
            m_subscriptions[i] = subscription;
            save();
            emit subscriptionsChanged();
            return i;
        }
    }
    m_subscriptions.append(subscription);
    save();
    emit subscriptionsChanged();
    return m_subscriptions.size() - 1;
}

void ProxyStore::removeSubscription(const QString &id)
{
    for (int i = m_subscriptions.size() - 1; i >= 0; --i) {
        if (m_subscriptions[i].id == id) {
            m_subscriptions.removeAt(i);
        }
    }
    // 同时清掉该订阅带来的节点，避免留下孤儿。
    for (int i = m_nodes.size() - 1; i >= 0; --i) {
        if (m_nodes[i].subscriptionId == id) {
            m_nodes.removeAt(i);
        }
    }
    if (!nodeById(m_settings.activeNodeId).isValid()) {
        m_settings.activeNodeId = m_nodes.isEmpty() ? QString() : m_nodes.first().id;
    }
    save();
    emit subscriptionsChanged();
    emit nodesChanged();
}

ProxySubscription ProxyStore::subscriptionById(const QString &id) const
{
    for (const ProxySubscription &subscription : m_subscriptions) {
        if (subscription.id == id) {
            return subscription;
        }
    }
    return ProxySubscription();
}

int ProxyStore::replaceSubscriptionNodes(const QString &subscriptionId,
                                         const QList<ProxyNode> &nodes)
{
    if (subscriptionId.isEmpty()) {
        return 0;
    }
    // 记住当前选中的是不是这个订阅的节点，是的话更新后继续跟着同名节点走。
    QString activeEndpoint;
    const bool activeInThis = [&]() {
        const ProxyNode active = activeNode();
        if (active.id.isEmpty() || active.subscriptionId != subscriptionId) {
            return false;
        }
        activeEndpoint = active.address + QLatin1Char(':') + QString::number(active.port);
        return true;
    }();

    for (int i = m_nodes.size() - 1; i >= 0; --i) {
        if (m_nodes[i].subscriptionId == subscriptionId) {
            m_nodes.removeAt(i);
        }
    }
    for (const ProxyNode &node : nodes) {
        ProxyNode copy = node;
        copy.subscriptionId = subscriptionId;
        m_nodes.append(copy);
    }

    if (activeInThis) {
        for (const ProxyNode &node : nodes) {
            if (node.address + QLatin1Char(':') + QString::number(node.port) == activeEndpoint) {
                m_settings.activeNodeId = node.id;
                break;
            }
        }
    }
    if (!nodeById(m_settings.activeNodeId).isValid()) {
        m_settings.activeNodeId = m_nodes.isEmpty() ? QString() : m_nodes.first().id;
    }

    save();
    emit nodesChanged();
    return nodes.size();
}

int ProxyStore::nodeCountForSubscription(const QString &subscriptionId) const
{
    int count = 0;
    for (const ProxyNode &node : m_nodes) {
        if (node.subscriptionId == subscriptionId) {
            ++count;
        }
    }
    return count;
}
