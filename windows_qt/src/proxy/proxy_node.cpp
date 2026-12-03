#include "proxy_node.h"

#include <QJsonValue>
#include <QUuid>

QString proxyProtocolKey(ProxyProtocol protocol)
{
    switch (protocol) {
    case ProxyProtocol::Vmess:
        return QStringLiteral("vmess");
    case ProxyProtocol::Vless:
        return QStringLiteral("vless");
    case ProxyProtocol::Trojan:
        return QStringLiteral("trojan");
    case ProxyProtocol::Shadowsocks:
        return QStringLiteral("shadowsocks");
    case ProxyProtocol::Socks5:
        return QStringLiteral("socks");
    case ProxyProtocol::Http:
        return QStringLiteral("http");
    }
    return QStringLiteral("vless");
}

ProxyProtocol proxyProtocolFromKey(const QString &key)
{
    const QString lower = key.trimmed().toLower();
    if (lower == QStringLiteral("vmess")) {
        return ProxyProtocol::Vmess;
    }
    if (lower == QStringLiteral("trojan")) {
        return ProxyProtocol::Trojan;
    }
    if (lower == QStringLiteral("shadowsocks") || lower == QStringLiteral("ss")) {
        return ProxyProtocol::Shadowsocks;
    }
    if (lower == QStringLiteral("socks") || lower == QStringLiteral("socks5")) {
        return ProxyProtocol::Socks5;
    }
    if (lower == QStringLiteral("http") || lower == QStringLiteral("https")) {
        return ProxyProtocol::Http;
    }
    return ProxyProtocol::Vless;
}

QString proxyProtocolLabel(ProxyProtocol protocol)
{
    switch (protocol) {
    case ProxyProtocol::Vmess:
        return QStringLiteral("VMess");
    case ProxyProtocol::Vless:
        return QStringLiteral("VLESS");
    case ProxyProtocol::Trojan:
        return QStringLiteral("Trojan");
    case ProxyProtocol::Shadowsocks:
        return QStringLiteral("Shadowsocks");
    case ProxyProtocol::Socks5:
        return QStringLiteral("SOCKS5");
    case ProxyProtocol::Http:
        return QStringLiteral("HTTP");
    }
    return QStringLiteral("VLESS");
}

bool isProxyProtocolKey(const QString &key)
{
    const QString lower = key.trimmed().toLower();
    return lower == QStringLiteral("vmess") || lower == QStringLiteral("vless")
           || lower == QStringLiteral("trojan") || lower == QStringLiteral("shadowsocks")
           || lower == QStringLiteral("ss") || lower == QStringLiteral("socks")
           || lower == QStringLiteral("socks5") || lower == QStringLiteral("http");
}

QString ProxyNode::endpoint() const
{
    if (address.contains(QLatin1Char(':')) && !address.startsWith(QLatin1Char('['))) {
        return QStringLiteral("[%1]:%2").arg(address).arg(port);
    }
    return QStringLiteral("%1:%2").arg(address).arg(port);
}

ProxyNode ProxyNode::cloneWithNewId() const
{
    ProxyNode copy = *this;
    copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return copy;
}

namespace {
/// 只有值非空时才写入，保持配置文件干净。
void putString(QJsonObject &object, const char *key, const QString &value)
{
    if (!value.isEmpty()) {
        object.insert(QString::fromLatin1(key), value);
    }
}

QString readString(const QJsonObject &object, const char *key)
{
    return object.value(QString::fromLatin1(key)).toString();
}
} // namespace

QJsonObject ProxyNode::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("name"), name);
    object.insert(QStringLiteral("protocol"), proxyProtocolKey(protocol));
    putString(object, "address", address);
    object.insert(QStringLiteral("port"), port);
    putString(object, "uuid", uuid);
    if (alterId != 0) {
        object.insert(QStringLiteral("alterId"), alterId);
    }
    putString(object, "security", security);
    putString(object, "flow", flow);
    putString(object, "encryption", encryption);
    putString(object, "password", password);
    putString(object, "method", method);
    putString(object, "username", username);
    putString(object, "network", network);
    putString(object, "headerType", headerType);
    putString(object, "host", host);
    putString(object, "path", path);
    putString(object, "serviceName", serviceName);
    putString(object, "transportMode", transportMode);
    putString(object, "securityType", securityType);
    putString(object, "sni", sni);
    putString(object, "alpn", alpn);
    putString(object, "fingerprint", fingerprint);
    putString(object, "publicKey", publicKey);
    putString(object, "shortId", shortId);
    putString(object, "spiderX", spiderX);
    object.insert(QStringLiteral("udp"), udp);
    if (latencyMs >= 0) {
        object.insert(QStringLiteral("latencyMs"), static_cast<double>(latencyMs));
    }
    putString(object, "subscriptionId", subscriptionId);
    putString(object, "sourceUrl", sourceUrl);
    return object;
}

ProxyNode ProxyNode::fromJson(const QJsonObject &object)
{
    ProxyNode node;
    node.id = readString(object, "id");
    if (node.id.isEmpty()) {
        node.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    node.name = readString(object, "name");
    node.protocol = proxyProtocolFromKey(readString(object, "protocol"));
    node.address = readString(object, "address");
    node.port = object.value(QStringLiteral("port")).toInt(443);
    node.uuid = readString(object, "uuid");
    node.alterId = object.value(QStringLiteral("alterId")).toInt(0);
    node.security = readString(object, "security");
    node.flow = readString(object, "flow");
    node.encryption = readString(object, "encryption");
    node.password = readString(object, "password");
    node.method = readString(object, "method");
    node.username = readString(object, "username");
    node.network = readString(object, "network");
    if (node.network.isEmpty()) {
        node.network = QStringLiteral("tcp");
    }
    node.headerType = readString(object, "headerType");
    node.host = readString(object, "host");
    node.path = readString(object, "path");
    node.serviceName = readString(object, "serviceName");
    node.transportMode = readString(object, "transportMode");
    node.securityType = readString(object, "securityType");
    if (node.securityType.isEmpty()) {
        node.securityType = QStringLiteral("none");
    }
    node.sni = readString(object, "sni");
    node.alpn = readString(object, "alpn");
    node.fingerprint = readString(object, "fingerprint");
    node.publicKey = readString(object, "publicKey");
    node.shortId = readString(object, "shortId");
    node.spiderX = readString(object, "spiderX");
    node.udp = object.value(QStringLiteral("udp")).toBool(true);
    if (object.contains(QStringLiteral("latencyMs"))) {
        node.latencyMs = static_cast<qint64>(object.value(QStringLiteral("latencyMs")).toDouble(-1));
    }
    node.subscriptionId = readString(object, "subscriptionId");
    node.sourceUrl = readString(object, "sourceUrl");
    return node;
}

QJsonObject ProxySubscription::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("name"), name);
    object.insert(QStringLiteral("url"), url);
    object.insert(QStringLiteral("enabled"), enabled);
    object.insert(QStringLiteral("intervalHours"), intervalHours);
    object.insert(QStringLiteral("lastUpdate"), static_cast<double>(lastUpdate));
    object.insert(QStringLiteral("lastStatus"), lastStatus);
    object.insert(QStringLiteral("upload"), static_cast<double>(upload));
    object.insert(QStringLiteral("download"), static_cast<double>(download));
    object.insert(QStringLiteral("total"), static_cast<double>(total));
    object.insert(QStringLiteral("expire"), static_cast<double>(expire));
    return object;
}

ProxySubscription ProxySubscription::fromJson(const QJsonObject &object)
{
    ProxySubscription subscription;
    subscription.id = readString(object, "id");
    if (subscription.id.isEmpty()) {
        subscription.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    subscription.name = readString(object, "name");
    subscription.url = readString(object, "url");
    subscription.enabled = object.value(QStringLiteral("enabled")).toBool(true);
    subscription.intervalHours = object.value(QStringLiteral("intervalHours")).toInt(12);
    subscription.lastUpdate =
        static_cast<qint64>(object.value(QStringLiteral("lastUpdate")).toDouble(0));
    subscription.lastStatus = readString(object, "lastStatus");
    subscription.upload = static_cast<qint64>(object.value(QStringLiteral("upload")).toDouble(0));
    subscription.download = static_cast<qint64>(object.value(QStringLiteral("download")).toDouble(0));
    subscription.total = static_cast<qint64>(object.value(QStringLiteral("total")).toDouble(0));
    subscription.expire = static_cast<qint64>(object.value(QStringLiteral("expire")).toDouble(0));
    return subscription;
}

QJsonObject ProxySettings::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("mixedMode"), mixedMode);
    object.insert(QStringLiteral("mixedPort"), mixedPort);
    object.insert(QStringLiteral("socksPort"), socksPort);
    object.insert(QStringLiteral("httpPort"), httpPort);
    object.insert(QStringLiteral("allowLan"), allowLan);
    object.insert(QStringLiteral("udp"), udp);
    object.insert(QStringLiteral("logAccess"), logAccess);
    object.insert(QStringLiteral("routingMode"), routingMode);
    putString(object, "customDirect", customDirect);
    object.insert(QStringLiteral("enableSystemProxy"), enableSystemProxy);
    putString(object, "bypassList", bypassList);
    object.insert(QStringLiteral("restoreOnExit"), restoreOnExit);
    object.insert(QStringLiteral("autoStart"), autoStart);
    object.insert(QStringLiteral("appProxy"), appProxy);
    object.insert(QStringLiteral("subscriptionViaProxy"), subscriptionViaProxy);
    object.insert(QStringLiteral("autoUpdateSubscriptions"), autoUpdateSubscriptions);
    putString(object, "activeNodeId", activeNodeId);
    return object;
}

ProxySettings ProxySettings::fromJson(const QJsonObject &object)
{
    ProxySettings settings;
    settings.mixedMode = object.value(QStringLiteral("mixedMode")).toBool(true);
    settings.mixedPort = object.value(QStringLiteral("mixedPort")).toInt(10808);
    settings.socksPort = object.value(QStringLiteral("socksPort")).toInt(10808);
    settings.httpPort = object.value(QStringLiteral("httpPort")).toInt(10809);
    settings.allowLan = object.value(QStringLiteral("allowLan")).toBool(false);
    settings.udp = object.value(QStringLiteral("udp")).toBool(true);
    settings.logAccess = object.value(QStringLiteral("logAccess")).toBool(false);
    settings.routingMode = readString(object, "routingMode");
    if (settings.routingMode.isEmpty()) {
        settings.routingMode = QStringLiteral("bypass-lan");
    }
    settings.customDirect = readString(object, "customDirect");
    settings.enableSystemProxy = object.value(QStringLiteral("enableSystemProxy")).toBool(true);
    settings.bypassList = readString(object, "bypassList");
    settings.restoreOnExit = object.value(QStringLiteral("restoreOnExit")).toBool(true);
    settings.autoStart = object.value(QStringLiteral("autoStart")).toBool(false);
    settings.appProxy = object.value(QStringLiteral("appProxy")).toBool(true);
    settings.subscriptionViaProxy =
        object.value(QStringLiteral("subscriptionViaProxy")).toBool(true);
    settings.autoUpdateSubscriptions =
        object.value(QStringLiteral("autoUpdateSubscriptions")).toBool(true);
    settings.activeNodeId = readString(object, "activeNodeId");
    return settings;
}
