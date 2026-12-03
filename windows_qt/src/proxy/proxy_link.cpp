#include "proxy_link.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QUrl>
#include <QUuid>

namespace {

/// 百分号解码，链接里的备注经常是 URL 编码的中文。
QString urlDecode(const QString &text)
{
    return QUrl::fromPercentEncoding(text.toUtf8());
}

/// 把 "a=1&b=2" 形式的查询串拆成键值表（键统一小写）。
QHash<QString, QString> parseQuery(const QString &query)
{
    QHash<QString, QString> result;
    const QStringList pairs = query.split(QLatin1Char('&'), Qt::SkipEmptyParts);
    for (const QString &pair : pairs) {
        const int index = pair.indexOf(QLatin1Char('='));
        if (index < 0) {
            result.insert(pair.toLower(), QString());
        } else {
            result.insert(pair.left(index).toLower(), urlDecode(pair.mid(index + 1)));
        }
    }
    return result;
}

/// 拆分 "host:port"，兼容 [IPv6]:port。
bool splitHostPort(const QString &text, QString *host, int *port)
{
    QString work = text.trimmed();
    if (work.isEmpty()) {
        return false;
    }
    if (work.startsWith(QLatin1Char('['))) {
        const int close = work.indexOf(QLatin1Char(']'));
        if (close < 0) {
            return false;
        }
        *host = work.mid(1, close - 1);
        const int colon = work.indexOf(QLatin1Char(':'), close);
        if (colon < 0) {
            return false;
        }
        *port = work.mid(colon + 1).toInt();
        return *port > 0;
    }
    const int colon = work.lastIndexOf(QLatin1Char(':'));
    if (colon <= 0) {
        return false;
    }
    *host = work.left(colon);
    *port = work.mid(colon + 1).toInt();
    return *port > 0;
}

/// 去掉链接里的 #备注 与 ?查询，返回主体部分。
QString linkBody(const QString &link, QString *fragment, QString *query)
{
    QString work = link.trimmed();
    fragment->clear();
    query->clear();
    const int hash = work.indexOf(QLatin1Char('#'));
    if (hash >= 0) {
        *fragment = urlDecode(work.mid(hash + 1));
        work = work.left(hash);
    }
    const int question = work.indexOf(QLatin1Char('?'));
    if (question >= 0) {
        *query = work.mid(question + 1);
        work = work.left(question);
    }
    return work;
}

/// 把 network 字段归一成内核认识的取值。
QString normalizeNetwork(const QString &network)
{
    QString value = network.trimmed().toLower();
    if (value.isEmpty() || value == QStringLiteral("tcp") || value == QStringLiteral("raw")) {
        return QStringLiteral("tcp");
    }
    if (value == QStringLiteral("ws") || value == QStringLiteral("websocket")) {
        return QStringLiteral("ws");
    }
    if (value == QStringLiteral("grpc") || value == QStringLiteral("gun")) {
        return QStringLiteral("grpc");
    }
    if (value == QStringLiteral("h2") || value == QStringLiteral("http")) {
        // 新内核移除了 HTTP 传输，统一迁移到 XHTTP。
        return QStringLiteral("xhttp");
    }
    if (value == QStringLiteral("httpupgrade")) {
        return QStringLiteral("httpupgrade");
    }
    if (value == QStringLiteral("xhttp") || value == QStringLiteral("splithttp")) {
        return QStringLiteral("xhttp");
    }
    if (value == QStringLiteral("kcp") || value == QStringLiteral("mkcp")) {
        return QStringLiteral("kcp");
    }
    if (value == QStringLiteral("quic")) {
        return QStringLiteral("quic");
    }
    return value;
}

/// 把 security 字段归一成 none / tls / reality。
QString normalizeSecurity(const QString &security)
{
    const QString value = security.trimmed().toLower();
    if (value == QStringLiteral("tls") || value == QStringLiteral("xtls")) {
        return QStringLiteral("tls");
    }
    if (value == QStringLiteral("reality")) {
        return QStringLiteral("reality");
    }
    return QStringLiteral("none");
}

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

// ------------------------------------------------------------------ vmess

ProxyNode parseVmess(const QString &body, const QString &name, QString *error)
{
    ProxyNode node;
    node.protocol = ProxyProtocol::Vmess;
    node.id = newId();
    node.name = name;
    node.security = QStringLiteral("auto");

    QByteArray raw = decodeBase64Loose(body);
    if (raw.isEmpty() || !raw.trimmed().startsWith('{')) {
        // 少数客户端会直接给明文 JSON。
        raw = body.toUtf8();
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(raw, &parseError);
    if (document.isNull() || !document.isObject()) {
        if (error) {
            *error = QStringLiteral("VMess 链接内容不是合法的 JSON");
        }
        return ProxyNode();
    }
    const QJsonObject object = document.object();

    node.address = object.value(QStringLiteral("add")).toString().trimmed();
    node.port = object.value(QStringLiteral("port")).toVariant().toInt();
    node.uuid = object.value(QStringLiteral("id")).toString().trimmed();
    node.alterId = object.value(QStringLiteral("aid")).toVariant().toInt();
    const QString scy = object.value(QStringLiteral("scy")).toString();
    if (!scy.isEmpty()) {
        node.security = scy;
    }
    const QString remark = object.value(QStringLiteral("ps")).toString();
    if (!remark.isEmpty()) {
        node.name = remark;
    }
    node.network = normalizeNetwork(object.value(QStringLiteral("net")).toString());
    node.headerType = object.value(QStringLiteral("type")).toString().toLower();
    node.host = object.value(QStringLiteral("host")).toString();
    node.path = object.value(QStringLiteral("path")).toString();
    node.serviceName = object.value(QStringLiteral("path")).toString();
    node.securityType = normalizeSecurity(object.value(QStringLiteral("tls")).toString());
    node.sni = object.value(QStringLiteral("sni")).toString();
    node.alpn = object.value(QStringLiteral("alpn")).toString();
    node.fingerprint = object.value(QStringLiteral("fp")).toString();
    node.publicKey = object.value(QStringLiteral("pbk")).toString();
    node.shortId = object.value(QStringLiteral("sid")).toString();
    node.spiderX = object.value(QStringLiteral("spx")).toString();

    if (node.address.isEmpty() || node.port <= 0 || node.uuid.isEmpty()) {
        if (error) {
            *error = QStringLiteral("VMess 链接缺少地址、端口或用户 ID");
        }
        return ProxyNode();
    }
    if (node.name.isEmpty()) {
        node.name = node.endpoint();
    }
    return node;
}

// ------------------------------------------------------------------ vless

ProxyNode parseVless(const QString &body, const QString &name, const QString &query,
                     const QString &fragmentText, QString *error)
{
    ProxyNode node;
    node.protocol = ProxyProtocol::Vless;
    node.id = newId();
    node.name = name;
    node.encryption = QStringLiteral("none");

    // body 形如 uuid@host:port
    const int at = body.indexOf(QLatin1Char('@'));
    if (at <= 0) {
        if (error) {
            *error = QStringLiteral("VLESS 链接缺少用户 ID 或服务器地址");
        }
        return ProxyNode();
    }
    node.uuid = urlDecode(body.left(at));
    QString host;
    int port = 0;
    if (!splitHostPort(body.mid(at + 1), &host, &port)) {
        if (error) {
            *error = QStringLiteral("VLESS 链接的服务器地址格式不正确");
        }
        return ProxyNode();
    }
    node.address = host;
    node.port = port;

    const QHash<QString, QString> params = parseQuery(query);
    node.encryption = params.value(QStringLiteral("encryption"), QStringLiteral("none"));
    node.flow = params.value(QStringLiteral("flow"));
    node.securityType = normalizeSecurity(params.value(QStringLiteral("security")));
    node.network = normalizeNetwork(params.value(QStringLiteral("type")));
    node.headerType = params.value(QStringLiteral("headertype"));
    node.host = params.value(QStringLiteral("host"));
    node.path = params.value(QStringLiteral("path"));
    node.serviceName = params.value(QStringLiteral("servicename"));
    node.transportMode = params.value(QStringLiteral("mode"));
    node.sni = params.value(QStringLiteral("sni"), params.value(QStringLiteral("peer")));
    node.alpn = params.value(QStringLiteral("alpn"));
    node.fingerprint = params.value(QStringLiteral("fp"));
    node.publicKey = params.value(QStringLiteral("pbk"));
    node.shortId = params.value(QStringLiteral("sid"));
    node.spiderX = params.value(QStringLiteral("spx"));

    if (node.sni.isEmpty()) {
        node.sni = fragmentText;
    }
    if (node.name.isEmpty()) {
        node.name = node.endpoint();
    }
    return node;
}

// ----------------------------------------------------------------- trojan

ProxyNode parseTrojan(const QString &body, const QString &name, const QString &query,
                      QString *error)
{
    ProxyNode node;
    node.protocol = ProxyProtocol::Trojan;
    node.id = newId();
    node.name = name;

    const int at = body.indexOf(QLatin1Char('@'));
    if (at <= 0) {
        if (error) {
            *error = QStringLiteral("Trojan 链接缺少密码或服务器地址");
        }
        return ProxyNode();
    }
    node.password = urlDecode(body.left(at));
    QString host;
    int port = 0;
    if (!splitHostPort(body.mid(at + 1), &host, &port)) {
        if (error) {
            *error = QStringLiteral("Trojan 链接的服务器地址格式不正确");
        }
        return ProxyNode();
    }
    node.address = host;
    node.port = port;

    const QHash<QString, QString> params = parseQuery(query);
    node.securityType = normalizeSecurity(params.value(QStringLiteral("security"),
                                                      QStringLiteral("tls")));
    // 未显式声明 security 的传统 trojan 链接默认走 TLS。
    if (node.securityType == QStringLiteral("none")
        && !params.contains(QStringLiteral("security"))) {
        node.securityType = QStringLiteral("tls");
    }
    node.network = normalizeNetwork(params.value(QStringLiteral("type")));
    node.headerType = params.value(QStringLiteral("headertype"));
    node.host = params.value(QStringLiteral("host"));
    node.path = params.value(QStringLiteral("path"));
    node.serviceName = params.value(QStringLiteral("servicename"));
    node.transportMode = params.value(QStringLiteral("mode"));
    node.sni = params.value(QStringLiteral("sni"), params.value(QStringLiteral("peer")));
    node.alpn = params.value(QStringLiteral("alpn"));
    node.fingerprint = params.value(QStringLiteral("fp"));

    if (node.name.isEmpty()) {
        node.name = node.endpoint();
    }
    return node;
}

// ------------------------------------------------------------- shadowsocks

ProxyNode parseShadowsocks(const QString &body, const QString &name, QString *error)
{
    ProxyNode node;
    node.protocol = ProxyProtocol::Shadowsocks;
    node.id = newId();
    node.name = name;
    node.method = QStringLiteral("aes-256-gcm");

    QString work = body;
    // 去掉可能残留的 plugin 之外的查询串（linkBody 已处理，此处仅兜底）。
    const int question = work.indexOf(QLatin1Char('?'));
    if (question >= 0) {
        work = work.left(question);
    }

    if (work.contains(QLatin1Char('@'))) {
        // SIP002：ss://base64(method:password)@host:port 或明文 userinfo
        const int at = work.lastIndexOf(QLatin1Char('@'));
        const QString userinfo = work.left(at);
        QString host;
        int port = 0;
        if (!splitHostPort(work.mid(at + 1), &host, &port)) {
            if (error) {
                *error = QStringLiteral("Shadowsocks 链接的服务器地址格式不正确");
            }
            return ProxyNode();
        }
        node.address = host;
        node.port = port;

        QString credentials = urlDecode(userinfo);
        if (!credentials.contains(QLatin1Char(':'))) {
            const QByteArray decoded = decodeBase64Loose(userinfo);
            if (!decoded.isEmpty()) {
                credentials = QString::fromUtf8(decoded);
            }
        }
        const int colon = credentials.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            if (error) {
                *error = QStringLiteral("Shadowsocks 链接缺少加密方法或密码");
            }
            return ProxyNode();
        }
        node.method = credentials.left(colon).trimmed().toLower();
        node.password = credentials.mid(colon + 1);
    } else {
        // 旧格式：ss://base64(method:password@host:port)
        const QByteArray decoded = decodeBase64Loose(work);
        const QString text = QString::fromUtf8(decoded).trimmed();
        const int at = text.lastIndexOf(QLatin1Char('@'));
        if (at <= 0) {
            if (error) {
                *error = QStringLiteral("Shadowsocks 链接格式无法识别");
            }
            return ProxyNode();
        }
        const QString credentials = text.left(at);
        QString host;
        int port = 0;
        if (!splitHostPort(text.mid(at + 1), &host, &port)) {
            if (error) {
                *error = QStringLiteral("Shadowsocks 链接的服务器地址格式不正确");
            }
            return ProxyNode();
        }
        node.address = host;
        node.port = port;
        const int colon = credentials.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            if (error) {
                *error = QStringLiteral("Shadowsocks 链接缺少加密方法");
            }
            return ProxyNode();
        }
        node.method = credentials.left(colon).trimmed().toLower();
        node.password = credentials.mid(colon + 1);
    }

    if (node.password.isEmpty()) {
        if (error) {
            *error = QStringLiteral("Shadowsocks 链接缺少密码");
        }
        return ProxyNode();
    }
    if (node.name.isEmpty()) {
        node.name = node.endpoint();
    }
    return node;
}

// ------------------------------------------------------- socks / http 上级

ProxyNode parseUpstream(const QString &scheme, const QString &body, const QString &name,
                        QString *error)
{
    ProxyNode node;
    node.protocol = scheme == QStringLiteral("socks") ? ProxyProtocol::Socks5
                                                      : ProxyProtocol::Http;
    node.id = newId();
    node.name = name;

    QString addressPart = body;
    QString credentials;
    const int at = body.lastIndexOf(QLatin1Char('@'));
    if (at >= 0) {
        credentials = urlDecode(body.left(at));
        addressPart = body.mid(at + 1);
    }
    QString host;
    int port = 0;
    if (!splitHostPort(addressPart, &host, &port)) {
        if (error) {
            *error = QStringLiteral("代理链接的服务器地址格式不正确");
        }
        return ProxyNode();
    }
    node.address = host;
    node.port = port;
    if (!credentials.isEmpty()) {
        const int colon = credentials.indexOf(QLatin1Char(':'));
        if (colon >= 0) {
            node.username = credentials.left(colon);
            node.password = credentials.mid(colon + 1);
        } else {
            node.username = credentials;
        }
    }
    if (node.name.isEmpty()) {
        node.name = node.endpoint();
    }
    return node;
}

} // namespace

QByteArray decodeBase64Loose(const QString &text)
{
    QString clean;
    clean.reserve(text.size());
    for (const QChar ch : text) {
        if (ch.isSpace()) {
            continue;
        }
        if (ch == QLatin1Char('-')) {
            clean.append(QLatin1Char('+'));
        } else if (ch == QLatin1Char('_')) {
            clean.append(QLatin1Char('/'));
        } else {
            clean.append(ch);
        }
    }
    while (clean.size() % 4 != 0) {
        clean.append(QLatin1Char('='));
    }
    return QByteArray::fromBase64(clean.toLatin1(), QByteArray::Base64Encoding);
}

QString encodeBase64Loose(const QByteArray &bytes)
{
    return QString::fromLatin1(bytes.toBase64());
}

QString linkFragmentName(const QString &link)
{
    const int hash = link.indexOf(QLatin1Char('#'));
    if (hash < 0) {
        return QString();
    }
    return urlDecode(link.mid(hash + 1)).trimmed();
}

ProxyNode parseProxyLink(const QString &link, QString *error)
{
    const QString trimmed = link.trimmed();
    if (error) {
        error->clear();
    }
    if (trimmed.isEmpty()) {
        if (error) {
            *error = QStringLiteral("链接为空");
        }
        return ProxyNode();
    }

    const int schemeEnd = trimmed.indexOf(QStringLiteral("://"));
    if (schemeEnd <= 0) {
        if (error) {
            *error = QStringLiteral("不是可识别的分享链接：%1").arg(trimmed.left(32));
        }
        return ProxyNode();
    }
    const QString scheme = trimmed.left(schemeEnd).toLower();

    QString fragment;
    QString query;
    QString body;

    if (scheme == QStringLiteral("vmess")) {
        body = linkBody(trimmed, &fragment, &query);
        body = body.mid(schemeEnd + 3);
        return parseVmess(body, fragment, error);
    }
    if (scheme == QStringLiteral("ssr")) {
        if (error) {
            *error = QStringLiteral("ShadowsocksR 内核不支持，请改用其它节点");
        }
        return ProxyNode();
    }
    if (scheme == QStringLiteral("hysteria") || scheme == QStringLiteral("hysteria2")
        || scheme == QStringLiteral("hy2") || scheme == QStringLiteral("tuic")
        || scheme == QStringLiteral("wireguard") || scheme == QStringLiteral("juicity")) {
        if (error) {
            *error = QStringLiteral("%1 协议内核不支持，请改用 VMess/VLESS 等节点").arg(scheme);
        }
        return ProxyNode();
    }

    body = linkBody(trimmed, &fragment, &query);
    body = body.mid(schemeEnd + 3);

    if (scheme == QStringLiteral("vless")) {
        return parseVless(body, fragment, query, fragment, error);
    }
    if (scheme == QStringLiteral("trojan") || scheme == QStringLiteral("trojan-go")) {
        return parseTrojan(body, fragment, query, error);
    }
    if (scheme == QStringLiteral("ss")) {
        return parseShadowsocks(body, fragment, error);
    }
    if (scheme == QStringLiteral("socks") || scheme == QStringLiteral("socks5")
        || scheme == QStringLiteral("socks5h")) {
        return parseUpstream(QStringLiteral("socks"), body, fragment, error);
    }
    if (scheme == QStringLiteral("http") || scheme == QStringLiteral("https")) {
        // http(s) 也常被用作订阅地址，必须同时带端口才当作节点处理。
        if (!body.contains(QLatin1Char(':'))) {
            if (error) {
                *error = QStringLiteral("看起来是网址而不是代理链接");
            }
            return ProxyNode();
        }
        return parseUpstream(QStringLiteral("http"), body, fragment, error);
    }

    if (error) {
        *error = QStringLiteral("不支持的链接类型：%1://").arg(scheme);
    }
    return ProxyNode();
}

ProxyParseResult parseProxyLinks(const QString &text)
{
    ProxyParseResult result;
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("[\r\n]")),
                                         Qt::SkipEmptyParts);
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))
            || line.startsWith(QLatin1String("//"))) {
            continue;
        }
        if (!line.contains(QStringLiteral("://"))) {
            // 可能是没有换行的多条链接被空格分隔。
            const QStringList parts = line.split(QRegularExpression(QStringLiteral("\\s+")),
                                                 Qt::SkipEmptyParts);
            for (const QString &part : parts) {
                if (!part.contains(QStringLiteral("://"))) {
                    continue;
                }
                QString reason;
                const ProxyNode node = parseProxyLink(part, &reason);
                if (node.isValid()) {
                    result.nodes.append(node);
                } else if (!reason.isEmpty()) {
                    result.errors.append(reason);
                }
            }
            continue;
        }
        QString reason;
        const ProxyNode node = parseProxyLink(line, &reason);
        if (node.isValid()) {
            result.nodes.append(node);
        } else if (!reason.isEmpty()) {
            result.errors.append(reason);
        }
    }
    return result;
}

ProxyParseResult parseSubscriptionPayload(const QByteArray &payload)
{
    ProxyParseResult result;
    const QString text = QString::fromUtf8(payload).trimmed();
    if (text.isEmpty()) {
        result.errors.append(QStringLiteral("订阅内容为空"));
        return result;
    }

    // 1) 本程序导出的 JSON
    if (text.startsWith(QLatin1Char('{'))) {
        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
        if (document.isObject()) {
            const QJsonArray array = document.object().value(QStringLiteral("nodes")).toArray();
            for (const QJsonValue &value : array) {
                const ProxyNode node = ProxyNode::fromJson(value.toObject());
                if (node.isValid()) {
                    result.nodes.append(node);
                }
            }
            if (!result.nodes.isEmpty()) {
                return result;
            }
        }
        result.errors.append(QStringLiteral("订阅 JSON 中没有可用的节点"));
        return result;
    }

    // 2) 明文多行链接
    if (text.contains(QStringLiteral("://"))) {
        return parseProxyLinks(text);
    }

    // 3) 整段 Base64
    const QByteArray decoded = decodeBase64Loose(text);
    const QString inner = QString::fromUtf8(decoded).trimmed();
    if (!inner.isEmpty() && inner.contains(QStringLiteral("://"))) {
        ProxyParseResult parsed = parseProxyLinks(inner);
        if (!parsed.ok()) {
            parsed.errors.append(QStringLiteral("订阅内容无法解析出节点"));
        }
        return parsed;
    }

    result.errors.append(QStringLiteral("订阅内容既不是链接列表也不是 Base64"));
    return result;
}

QString nodeToLink(const ProxyNode &node)
{
    const QString name = node.name.isEmpty() ? node.endpoint() : node.name;
    const QString encodedName = QString::fromLatin1(QUrl::toPercentEncoding(name));

    if (node.protocol == ProxyProtocol::Vmess) {
        QJsonObject object;
        object.insert(QStringLiteral("v"), QStringLiteral("2"));
        object.insert(QStringLiteral("ps"), name);
        object.insert(QStringLiteral("add"), node.address);
        object.insert(QStringLiteral("port"), QString::number(node.port));
        object.insert(QStringLiteral("id"), node.uuid);
        object.insert(QStringLiteral("aid"), QString::number(node.alterId));
        object.insert(QStringLiteral("scy"),
                      node.security.isEmpty() ? QStringLiteral("auto") : node.security);
        object.insert(QStringLiteral("net"), node.network);
        object.insert(QStringLiteral("type"), node.headerType);
        object.insert(QStringLiteral("host"), node.host);
        object.insert(QStringLiteral("path"), node.path);
        object.insert(QStringLiteral("tls"),
                      node.securityType == QStringLiteral("none")
                          ? QString()
                          : node.securityType);
        object.insert(QStringLiteral("sni"), node.sni);
        object.insert(QStringLiteral("alpn"), node.alpn);
        object.insert(QStringLiteral("fp"), node.fingerprint);
        if (!node.publicKey.isEmpty()) {
            object.insert(QStringLiteral("pbk"), node.publicKey);
            object.insert(QStringLiteral("sid"), node.shortId);
            object.insert(QStringLiteral("spx"), node.spiderX);
        }
        const QByteArray json = QJsonDocument(object).toJson(QJsonDocument::Compact);
        return QStringLiteral("vmess://") + encodeBase64Loose(json);
    }

    QString query;
    auto append = [&query](const QString &key, const QString &value) {
        if (value.isEmpty()) {
            return;
        }
        if (!query.isEmpty()) {
            query.append(QLatin1Char('&'));
        }
        query.append(key);
        query.append(QLatin1Char('='));
        query.append(QString::fromLatin1(QUrl::toPercentEncoding(value)));
    };

    if (node.protocol == ProxyProtocol::Vless) {
        append(QStringLiteral("encryption"), QStringLiteral("none"));
        append(QStringLiteral("security"), node.securityType);
        append(QStringLiteral("type"), node.network);
        append(QStringLiteral("host"), node.host);
        append(QStringLiteral("path"), node.path);
        append(QStringLiteral("serviceName"), node.serviceName);
        append(QStringLiteral("mode"), node.transportMode);
        append(QStringLiteral("sni"), node.sni);
        append(QStringLiteral("alpn"), node.alpn);
        append(QStringLiteral("fp"), node.fingerprint);
        append(QStringLiteral("flow"), node.flow);
        append(QStringLiteral("pbk"), node.publicKey);
        append(QStringLiteral("sid"), node.shortId);
        append(QStringLiteral("spx"), node.spiderX);
        return QStringLiteral("vless://%1@%2?%3#%4")
            .arg(node.uuid, node.endpoint(), query, encodedName);
    }
    if (node.protocol == ProxyProtocol::Trojan) {
        append(QStringLiteral("security"), node.securityType);
        append(QStringLiteral("type"), node.network);
        append(QStringLiteral("host"), node.host);
        append(QStringLiteral("path"), node.path);
        append(QStringLiteral("serviceName"), node.serviceName);
        append(QStringLiteral("sni"), node.sni);
        append(QStringLiteral("alpn"), node.alpn);
        append(QStringLiteral("fp"), node.fingerprint);
        return QStringLiteral("trojan://%1@%2?%3#%4")
            .arg(QString::fromLatin1(QUrl::toPercentEncoding(node.password)), node.endpoint(),
                 query, encodedName);
    }
    if (node.protocol == ProxyProtocol::Shadowsocks) {
        const QString credentials = QStringLiteral("%1:%2").arg(node.method, node.password);
        return QStringLiteral("ss://%1@%2#%3")
            .arg(encodeBase64Loose(credentials.toUtf8()), node.endpoint(), encodedName);
    }

    // socks / http 上级代理
    const QString scheme =
        node.protocol == ProxyProtocol::Socks5 ? QStringLiteral("socks") : QStringLiteral("http");
    if (node.username.isEmpty()) {
        return QStringLiteral("%1://%2#%3").arg(scheme, node.endpoint(), encodedName);
    }
    const QString credentials = QStringLiteral("%1:%2").arg(
        QString::fromLatin1(QUrl::toPercentEncoding(node.username)),
        QString::fromLatin1(QUrl::toPercentEncoding(node.password)));
    return QStringLiteral("%1://%2@%3#%4").arg(scheme, credentials, node.endpoint(), encodedName);
}
