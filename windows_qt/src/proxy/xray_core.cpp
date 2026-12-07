#include "xray_core.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

/// 局域网与内网地址一律直连，避免把内网请求也塞进隧道。
QJsonObject makeRule(const QString &outboundTag, const QStringList &ips,
                     const QStringList &domains)
{
    QJsonObject rule;
    rule.insert(QStringLiteral("type"), QStringLiteral("field"));
    rule.insert(QStringLiteral("outboundTag"), outboundTag);
    if (!ips.isEmpty()) {
        QJsonArray array;
        for (const QString &ip : ips) {
            array.append(ip);
        }
        rule.insert(QStringLiteral("ip"), array);
    }
    if (!domains.isEmpty()) {
        QJsonArray array;
        for (const QString &domain : domains) {
            array.append(domain);
        }
        rule.insert(QStringLiteral("domain"), array);
    }
    return rule;
}

/// 判断一行自定义规则是 IP/CIDR 还是域名。
bool looksLikeIp(const QString &value)
{
    static const QRegularExpression ipv4(QStringLiteral(R"(^(\d{1,3}\.){3}\d{1,3}(/\d{1,2})?$)"));
    static const QRegularExpression ipv6(QStringLiteral(R"(^[0-9a-fA-F:]+(/\d{1,3})?$)"));
    if (ipv4.match(value).hasMatch()) {
        return true;
    }
    return value.contains(QLatin1Char(':')) && ipv6.match(value).hasMatch();
}

/// 把用户填写的自定义直连清单拆成域名规则与 IP 规则。
void parseCustomDirect(const QString &text, QStringList *domains, QStringList *ips)
{
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("[\r\n]")),
                                        Qt::SkipEmptyParts);
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        if (line.startsWith(QLatin1String("geoip:"))) {
            ips->append(line);
            continue;
        }
        if (line.startsWith(QLatin1String("geosite:"))
            || line.startsWith(QLatin1String("domain:"))
            || line.startsWith(QLatin1String("full:"))
            || line.startsWith(QLatin1String("regexp:"))
            || line.startsWith(QLatin1String("keyword:"))
            || line.startsWith(QLatin1String("ext:"))) {
            domains->append(line);
            continue;
        }
        if (line.contains(QLatin1Char('/')) && looksLikeIp(line)) {
            ips->append(line);
            continue;
        }
        if (looksLikeIp(line)) {
            ips->append(line);
            continue;
        }
        domains->append(QStringLiteral("domain:") + line);
    }
}

QStringList splitList(const QString &text)
{
    QStringList result;
    const QStringList parts = text.split(QRegularExpression(QStringLiteral("[,;\\s]+")),
                                        Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        result.append(part.trimmed());
    }
    return result;
}

/// 传输层与安全层设置。所有协议共用，避免每个分支重复拼装。
QJsonObject buildStreamSettings(const ProxyNode &node)
{
    QJsonObject stream;
    QString network = node.network.isEmpty() ? QStringLiteral("tcp") : node.network;
    // 26.x 内核已移除 HTTP/h2 传输，历史节点统一按 XHTTP 处理。
    if (network == QStringLiteral("h2") || network == QStringLiteral("http")) {
        network = QStringLiteral("xhttp");
    }
    stream.insert(QStringLiteral("network"), network);

    // ---- 安全层 ----
    const QString sni = !node.sni.isEmpty()
                            ? node.sni
                            : (!node.host.isEmpty() ? node.host : node.address);
    const QString fingerprint =
        node.fingerprint.isEmpty() ? QStringLiteral("chrome") : node.fingerprint;

    if (node.securityType == QStringLiteral("tls")) {
        QJsonObject tls;
        tls.insert(QStringLiteral("serverName"), sni);
        tls.insert(QStringLiteral("fingerprint"), fingerprint);
        const QStringList alpn = splitList(node.alpn);
        if (!alpn.isEmpty()) {
            QJsonArray array;
            for (const QString &item : alpn) {
                array.append(item);
            }
            tls.insert(QStringLiteral("alpn"), array);
        }
        stream.insert(QStringLiteral("security"), QStringLiteral("tls"));
        stream.insert(QStringLiteral("tlsSettings"), tls);
    } else if (node.securityType == QStringLiteral("reality")) {
        QJsonObject reality;
        reality.insert(QStringLiteral("serverName"), sni);
        reality.insert(QStringLiteral("fingerprint"), fingerprint);
        reality.insert(QStringLiteral("publicKey"), node.publicKey);
        reality.insert(QStringLiteral("shortId"), node.shortId);
        reality.insert(QStringLiteral("spiderX"),
                       node.spiderX.isEmpty() ? QStringLiteral("/") : node.spiderX);
        stream.insert(QStringLiteral("security"), QStringLiteral("reality"));
        stream.insert(QStringLiteral("realitySettings"), reality);
    } else {
        stream.insert(QStringLiteral("security"), QStringLiteral("none"));
    }

    // ---- 传输层 ----
    if (network == QStringLiteral("ws")) {
        QJsonObject ws;
        ws.insert(QStringLiteral("path"), node.path.isEmpty() ? QStringLiteral("/") : node.path);
        if (!node.host.isEmpty()) {
            ws.insert(QStringLiteral("host"), node.host);
        }
        stream.insert(QStringLiteral("wsSettings"), ws);
    } else if (network == QStringLiteral("grpc")) {
        QJsonObject grpc;
        grpc.insert(QStringLiteral("serviceName"), node.serviceName);
        grpc.insert(QStringLiteral("multiMode"), node.transportMode == QStringLiteral("multi"));
        stream.insert(QStringLiteral("grpcSettings"), grpc);
    } else if (network == QStringLiteral("httpupgrade")) {
        QJsonObject upgrade;
        upgrade.insert(QStringLiteral("path"),
                       node.path.isEmpty() ? QStringLiteral("/") : node.path);
        if (!node.host.isEmpty()) {
            upgrade.insert(QStringLiteral("host"), node.host);
        }
        stream.insert(QStringLiteral("httpupgradeSettings"), upgrade);
    } else if (network == QStringLiteral("xhttp")) {
        QJsonObject xhttp;
        xhttp.insert(QStringLiteral("path"), node.path.isEmpty() ? QStringLiteral("/") : node.path);
        if (!node.host.isEmpty()) {
            xhttp.insert(QStringLiteral("host"), node.host);
        }
        xhttp.insert(QStringLiteral("mode"),
                     node.transportMode.isEmpty() ? QStringLiteral("auto") : node.transportMode);
        stream.insert(QStringLiteral("xhttpSettings"), xhttp);
    } else if (network == QStringLiteral("kcp")) {
        QJsonObject kcp;
        QJsonObject header;
        header.insert(QStringLiteral("type"),
                      node.headerType.isEmpty() ? QStringLiteral("none") : node.headerType);
        kcp.insert(QStringLiteral("header"), header);
        stream.insert(QStringLiteral("kcpSettings"), kcp);
    } else if (network == QStringLiteral("tcp")) {
        // 只有需要 http 伪装时才写 tcpSettings，其余情况留空最稳。
        if (node.headerType.compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0) {
            QJsonObject tcp;
            QJsonObject header;
            header.insert(QStringLiteral("type"), QStringLiteral("http"));
            QJsonObject request;
            QJsonArray path;
            path.append(node.path.isEmpty() ? QStringLiteral("/") : node.path);
            request.insert(QStringLiteral("path"), path);
            if (!node.host.isEmpty()) {
                QJsonObject headers;
                QJsonArray host;
                host.append(node.host);
                headers.insert(QStringLiteral("Host"), host);
                request.insert(QStringLiteral("headers"), headers);
            }
            header.insert(QStringLiteral("request"), request);
            tcp.insert(QStringLiteral("header"), header);
            stream.insert(QStringLiteral("tcpSettings"), tcp);
        }
    }

    return stream;
}

/// 生成单个出站（代理节点）。
QJsonObject buildOutbound(const ProxyNode &node, QString *error)
{
    QJsonObject outbound;
    outbound.insert(QStringLiteral("tag"), QStringLiteral("proxy"));

    const int port = node.port;
    const QString address = node.address;

    switch (node.protocol) {
    case ProxyProtocol::Vmess: {
        outbound.insert(QStringLiteral("protocol"), QStringLiteral("vmess"));
        if (node.uuid.isEmpty()) {
            if (error) {
                *error = QStringLiteral("VMess 节点缺少用户 ID");
            }
            return QJsonObject();
        }
        QJsonObject user;
        user.insert(QStringLiteral("id"), node.uuid);
        user.insert(QStringLiteral("alterId"), node.alterId);
        user.insert(QStringLiteral("security"),
                    node.security.isEmpty() ? QStringLiteral("auto") : node.security);
        user.insert(QStringLiteral("level"), 0);
        QJsonArray users;
        users.append(user);
        QJsonObject server;
        server.insert(QStringLiteral("address"), address);
        server.insert(QStringLiteral("port"), port);
        server.insert(QStringLiteral("users"), users);
        QJsonArray vnext;
        vnext.append(server);
        QJsonObject settings;
        settings.insert(QStringLiteral("vnext"), vnext);
        outbound.insert(QStringLiteral("settings"), settings);
        break;
    }
    case ProxyProtocol::Vless: {
        outbound.insert(QStringLiteral("protocol"), QStringLiteral("vless"));
        if (node.uuid.isEmpty()) {
            if (error) {
                *error = QStringLiteral("VLESS 节点缺少用户 ID");
            }
            return QJsonObject();
        }
        QJsonObject user;
        user.insert(QStringLiteral("id"), node.uuid);
        user.insert(QStringLiteral("encryption"), QStringLiteral("none"));
        user.insert(QStringLiteral("level"), 0);
        if (!node.flow.isEmpty()) {
            user.insert(QStringLiteral("flow"), node.flow);
        }
        QJsonArray users;
        users.append(user);
        QJsonObject server;
        server.insert(QStringLiteral("address"), address);
        server.insert(QStringLiteral("port"), port);
        server.insert(QStringLiteral("users"), users);
        QJsonArray vnext;
        vnext.append(server);
        QJsonObject settings;
        settings.insert(QStringLiteral("vnext"), vnext);
        outbound.insert(QStringLiteral("settings"), settings);
        break;
    }
    case ProxyProtocol::Trojan: {
        outbound.insert(QStringLiteral("protocol"), QStringLiteral("trojan"));
        if (node.password.isEmpty()) {
            if (error) {
                *error = QStringLiteral("Trojan 节点缺少密码");
            }
            return QJsonObject();
        }
        QJsonObject server;
        server.insert(QStringLiteral("address"), address);
        server.insert(QStringLiteral("port"), port);
        server.insert(QStringLiteral("password"), node.password);
        server.insert(QStringLiteral("level"), 0);
        QJsonArray servers;
        servers.append(server);
        QJsonObject settings;
        settings.insert(QStringLiteral("servers"), servers);
        outbound.insert(QStringLiteral("settings"), settings);
        break;
    }
    case ProxyProtocol::Shadowsocks: {
        outbound.insert(QStringLiteral("protocol"), QStringLiteral("shadowsocks"));
        if (node.method.isEmpty() || node.password.isEmpty()) {
            if (error) {
                *error = QStringLiteral("Shadowsocks 节点缺少加密方法或密码");
            }
            return QJsonObject();
        }
        QJsonObject server;
        server.insert(QStringLiteral("address"), address);
        server.insert(QStringLiteral("port"), port);
        server.insert(QStringLiteral("method"), node.method);
        server.insert(QStringLiteral("password"), node.password);
        server.insert(QStringLiteral("level"), 0);
        server.insert(QStringLiteral("uot"), node.udp);
        QJsonArray servers;
        servers.append(server);
        QJsonObject settings;
        settings.insert(QStringLiteral("servers"), servers);
        outbound.insert(QStringLiteral("settings"), settings);
        break;
    }
    case ProxyProtocol::Socks5:
    case ProxyProtocol::Http: {
        const bool isSocks = node.protocol == ProxyProtocol::Socks5;
        outbound.insert(QStringLiteral("protocol"),
                        isSocks ? QStringLiteral("socks") : QStringLiteral("http"));
        QJsonObject server;
        server.insert(QStringLiteral("address"), address);
        server.insert(QStringLiteral("port"), port);
        if (!node.username.isEmpty()) {
            QJsonObject user;
            user.insert(QStringLiteral("user"), node.username);
            user.insert(QStringLiteral("pass"), node.password);
            if (isSocks) {
                user.insert(QStringLiteral("level"), 0);
            }
            QJsonArray users;
            users.append(user);
            server.insert(QStringLiteral("users"), users);
        }
        QJsonArray servers;
        servers.append(server);
        QJsonObject settings;
        settings.insert(QStringLiteral("servers"), servers);
        outbound.insert(QStringLiteral("settings"), settings);
        break;
    }
    }

    outbound.insert(QStringLiteral("streamSettings"), buildStreamSettings(node));
    return outbound;
}

} // namespace

QString XrayCore::targetArchitecture()
{
#ifdef Q_OS_WIN
    // IsWow64Process2 能区分「进程本身是 x64、系统其实是 ARM64」，
    // 这样在模拟层里运行时也能挑到原生内核。
    using IsWow64Process2Fn = BOOL(WINAPI *)(HANDLE, USHORT *, USHORT *);
    const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (kernel) {
        auto fn = reinterpret_cast<IsWow64Process2Fn>(
            reinterpret_cast<void *>(GetProcAddress(kernel, "IsWow64Process2")));
        if (fn) {
            USHORT processMachine = 0;
            USHORT nativeMachine = 0;
            if (fn(GetCurrentProcess(), &processMachine, &nativeMachine)) {
                if (nativeMachine == IMAGE_FILE_MACHINE_ARM64) {
                    return QStringLiteral("arm64");
                }
                return QStringLiteral("x64");
            }
        }
    }
    SYSTEM_INFO info{};
    GetNativeSystemInfo(&info);
    if (info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64) {
        return QStringLiteral("arm64");
    }
#endif
    return QStringLiteral("x64");
}

QString XrayCore::dataDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                        + QStringLiteral("/proxy");
    QDir().mkpath(dir);
    return dir;
}

QString XrayCore::resolveCoreDir()
{
    const QString arch = targetArchitecture();
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList candidates;
    candidates << appDir + QStringLiteral("/xray/") + arch;
    candidates << appDir + QStringLiteral("/xray");
    candidates << appDir;
    // 开发期直接跑构建产物时，向上找仓库里的 XrayCores 目录。
    const QString coreFolder = arch == QStringLiteral("arm64")
                                   ? QStringLiteral("Xray-windows-arm64-v8a")
                                   : QStringLiteral("Xray-windows-64");
    QDir probe(appDir);
    for (int depth = 0; depth < 5; ++depth) {
        candidates << probe.absoluteFilePath(QStringLiteral("XrayCores/") + coreFolder);
        candidates << probe.absoluteFilePath(QStringLiteral("../XrayCores/") + coreFolder);
        if (!probe.cdUp()) {
            break;
        }
    }
    for (const QString &candidate : candidates) {
        const QDir dir(candidate);
        if (dir.exists()) {
            const QFileInfo exe(dir.absoluteFilePath(QStringLiteral("xray.exe")));
            if (exe.exists() && exe.isFile()) {
                return dir.absolutePath();
            }
        }
    }
    return QString();
}

QString XrayCore::resolveCorePath()
{
    const QString dir = resolveCoreDir();
    if (dir.isEmpty()) {
        return QString();
    }
    return QDir(dir).absoluteFilePath(QStringLiteral("xray.exe"));
}

QByteArray XrayCore::buildConfig(const ProxyNode &node, const ProxySettings &settings,
                                 QString *error)
{
    if (!node.isValid()) {
        if (error) {
            *error = QStringLiteral("没有可用的代理节点，请先导入或添加一个节点");
        }
        return QByteArray();
    }

    // 26.x 内核的安全策略：VLESS / Trojan 只允许以明文连接内网地址，
    // 公网必须 TLS 或 REALITY。提前拦下来，比让内核启动后秒退更好解释。
    if ((node.protocol == ProxyProtocol::Vless || node.protocol == ProxyProtocol::Trojan)
        && node.securityType == QStringLiteral("none") && !isPrivateAddress(node.address)) {
        if (error) {
            *error = QStringLiteral("%1 明文连接会被内核拒绝：请把该节点的安全层改成 TLS / "
                                    "REALITY，或改用 VMess / Shadowsocks 节点。")
                         .arg(proxyProtocolLabel(node.protocol));
        }
        return QByteArray();
    }

    QString outboundError;
    const QJsonObject proxyOutbound = buildOutbound(node, &outboundError);
    if (proxyOutbound.isEmpty()) {
        if (error) {
            *error = outboundError;
        }
        return QByteArray();
    }

    const QString listen = settings.allowLan ? QStringLiteral("0.0.0.0")
                                             : QStringLiteral("127.0.0.1");

    QJsonArray inbounds;
    auto makeInbound = [&](const QString &tag, int port, const QString &protocol) {
        QJsonObject inbound;
        inbound.insert(QStringLiteral("tag"), tag);
        inbound.insert(QStringLiteral("port"), port);
        inbound.insert(QStringLiteral("listen"), listen);
        inbound.insert(QStringLiteral("protocol"), protocol);
        if (protocol == QStringLiteral("socks")) {
            QJsonObject socksSettings;
            socksSettings.insert(QStringLiteral("udp"), settings.udp);
            socksSettings.insert(QStringLiteral("auth"), QStringLiteral("noauth"));
            inbound.insert(QStringLiteral("settings"), socksSettings);
        } else {
            inbound.insert(QStringLiteral("settings"), QJsonObject());
        }
        QJsonObject sniffing;
        sniffing.insert(QStringLiteral("enabled"), true);
        QJsonArray overrides;
        overrides.append(QStringLiteral("http"));
        overrides.append(QStringLiteral("tls"));
        overrides.append(QStringLiteral("quic"));
        sniffing.insert(QStringLiteral("destOverride"), overrides);
        sniffing.insert(QStringLiteral("routeOnly"), false);
        inbound.insert(QStringLiteral("sniffing"), sniffing);
        return inbound;
    };

    if (settings.mixedMode) {
        // Xray 的 socks 入站同时接受 HTTP 代理请求，一个端口就够。
        inbounds.append(makeInbound(QStringLiteral("mixed-in"), settings.mixedPort,
                                    QStringLiteral("socks")));
    } else {
        inbounds.append(makeInbound(QStringLiteral("socks-in"), settings.socksPort,
                                    QStringLiteral("socks")));
        inbounds.append(makeInbound(QStringLiteral("http-in"), settings.httpPort,
                                    QStringLiteral("http")));
    }

    QJsonArray outbounds;
    outbounds.append(proxyOutbound);

    QJsonObject direct;
    direct.insert(QStringLiteral("tag"), QStringLiteral("direct"));
    direct.insert(QStringLiteral("protocol"), QStringLiteral("freedom"));
    direct.insert(QStringLiteral("settings"), QJsonObject());
    // 26.x 起 freedom 的域名策略迁移到 sockopt，写在新位置才不会触发弃用警告。
    QJsonObject sockopt;
    sockopt.insert(QStringLiteral("domainStrategy"), QStringLiteral("UseIP"));
    direct.insert(QStringLiteral("sockopt"), sockopt);
    outbounds.append(direct);

    QJsonObject block;
    block.insert(QStringLiteral("tag"), QStringLiteral("block"));
    block.insert(QStringLiteral("protocol"), QStringLiteral("blackhole"));
    QJsonObject blockSettings;
    blockSettings.insert(QStringLiteral("response"), QJsonObject());
    block.insert(QStringLiteral("settings"), blockSettings);
    outbounds.append(block);

    // ---- 分流 ----
    QJsonArray rules;
    QString domainStrategy = QStringLiteral("AsIs");

    QStringList directDomains;
    QStringList directIps;

    // DNS 查询由内核自己发起（inboundTag = dns-in），单独给它一条出站规则：
    // 默认直连（用本地/国内 DNS），开启「DNS 走代理」后改为经节点查询，避免污染。
    QJsonArray dnsServers;
    if (settings.dnsEnabled) {
        auto appendDns = [&dnsServers](const QString &raw, const QString &domainRule) {
            const QStringList items = raw.split(
                QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
            for (const QString &item : items) {
                const QString entry = item.trimmed();
                if (entry.isEmpty()) {
                    continue;
                }
                QJsonObject server;
                server.insert(QStringLiteral("address"), entry);
                if (!domainRule.isEmpty()) {
                    QJsonArray domains;
                    domains.append(domainRule);
                    server.insert(QStringLiteral("domains"), domains);
                }
                dnsServers.append(server);
            }
        };
        appendDns(settings.dnsDomestic, QStringLiteral("geosite:cn"));
        appendDns(settings.dnsForeign, QStringLiteral("geosite:geolocation-!cn"));
    }

    if (!dnsServers.isEmpty()) {
        QJsonObject dnsRule;
        dnsRule.insert(QStringLiteral("type"), QStringLiteral("field"));
        QJsonArray dnsInboundTags;
        dnsInboundTags.append(QStringLiteral("dns-in"));
        dnsRule.insert(QStringLiteral("inboundTag"), dnsInboundTags);
        dnsRule.insert(QStringLiteral("outboundTag"),
                       settings.dnsViaProxy ? QStringLiteral("proxy")
                                            : QStringLiteral("direct"));
        rules.append(dnsRule);
        domainStrategy = QStringLiteral("IPIfNonMatch");
    }

    // 客户端自身的站点始终直连：这些请求走代理既慢又容易被站点风控，
    // 代理挂掉时还会连带把主界面打进「断网」状态。
    if (settings.bypassClientSite) {
        QStringList siteDomains;
        siteDomains.append(QStringLiteral("domain:jsspace.xyz"));
        siteDomains.append(QStringLiteral("full:jsspace.xyz"));
        rules.append(makeRule(QStringLiteral("direct"), QStringList(), siteDomains));
    }

    const QString mode = settings.routingMode;
    if (mode != QStringLiteral("global")) {
        directIps.append(QStringLiteral("geoip:private"));
    }
    if (mode == QStringLiteral("bypass-cn")) {
        directDomains.append(QStringLiteral("geosite:cn"));
        directIps.append(QStringLiteral("geoip:cn"));
        domainStrategy = QStringLiteral("IPIfNonMatch");
    } else if (mode == QStringLiteral("custom")) {
        parseCustomDirect(settings.customDirect, &directDomains, &directIps);
        domainStrategy = QStringLiteral("IPIfNonMatch");
    }

    if (!directIps.isEmpty()) {
        rules.append(makeRule(QStringLiteral("direct"), directIps, QStringList()));
    }
    if (!directDomains.isEmpty()) {
        rules.append(makeRule(QStringLiteral("direct"), QStringList(), directDomains));
    }

    QJsonObject routing;
    routing.insert(QStringLiteral("domainStrategy"), domainStrategy);
    routing.insert(QStringLiteral("rules"), rules);

    // 访问日志与错误日志都写到 stdout：界面里能实时看到每条请求、
    // DNS 查询与分流结果，这正是「实时代理信息」的来源。
    QJsonObject log;
    log.insert(QStringLiteral("loglevel"), QStringLiteral("info"));
    log.insert(QStringLiteral("access"), QString());
    log.insert(QStringLiteral("error"), QString());

    QJsonObject root;
    root.insert(QStringLiteral("log"), log);
    root.insert(QStringLiteral("inbounds"), inbounds);
    root.insert(QStringLiteral("outbounds"), outbounds);
    root.insert(QStringLiteral("routing"), routing);

    // DNS 段放在最后统一写入，没配服务器时不生成，保持默认解析行为。
    if (!dnsServers.isEmpty()) {
        QString strategy = settings.dnsQueryStrategy.trimmed();
        const QStringList allowed = {QStringLiteral("UseIP"), QStringLiteral("UseIPv4"),
                                     QStringLiteral("UseIPv6"), QStringLiteral("UseSystem")};
        if (!allowed.contains(strategy)) {
            strategy = QStringLiteral("UseIP");
        }
        dnsServers.append(QStringLiteral("localhost"));
        QJsonObject dns;
        dns.insert(QStringLiteral("tag"), QStringLiteral("dns-in"));
        dns.insert(QStringLiteral("queryStrategy"), strategy);
        dns.insert(QStringLiteral("servers"), dnsServers);
        root.insert(QStringLiteral("dns"), dns);
    }

    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

XrayCore::XrayCore(QObject *parent)
    : QObject(parent)
{
}

XrayCore::~XrayCore()
{
    if (m_process) {
        m_stopping = true;
        if (m_process->state() != QProcess::NotRunning) {
            m_process->kill();
            // 退出阶段只做短等待：内核进程已被强制结束，无需阻塞界面收尾。
            m_process->waitForFinished(800);
        }
        m_process->deleteLater();
        m_process = nullptr;
    }
}

bool XrayCore::isRunning() const
{
    return m_process && m_process->state() != QProcess::NotRunning;
}

QString XrayCore::versionText()
{
    if (!m_versionCache.isEmpty()) {
        return m_versionCache;
    }
    const QString core = resolveCorePath();
    if (core.isEmpty()) {
        return QString();
    }
    QProcess probe;
    probe.setProgram(core);
    probe.setArguments({QStringLiteral("version")});
#ifdef Q_OS_WIN
    probe.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
        args->startupInfo->dwFlags = STARTF_USESHOWWINDOW;
        args->startupInfo->wShowWindow = SW_HIDE;
    });
#endif
    probe.start();
    // 版本探测只在首次调用时发生，超时不宜过长，避免拖慢启动与设置页打开。
    if (!probe.waitForFinished(2000)) {
        probe.kill();
        probe.waitForFinished(500);
        return QString();
    }
    QString output = QString::fromUtf8(probe.readAllStandardOutput()).trimmed();
    if (output.isEmpty()) {
        output = QString::fromUtf8(probe.readAllStandardError()).trimmed();
    }
    m_versionCache = output.split(QLatin1Char('\n')).value(0).trimmed();
    return m_versionCache;
}

bool XrayCore::start(const ProxyNode &node, const ProxySettings &settings, QString *error)
{
    if (error) {
        error->clear();
    }
    const QString core = resolveCorePath();
    if (core.isEmpty()) {
        if (error) {
            *error = QStringLiteral("未找到 Xray 内核文件（xray/%1/xray.exe）")
                         .arg(targetArchitecture());
        }
        return false;
    }
    if (!node.isValid()) {
        if (error) {
            *error = QStringLiteral("请先选择一个可用的节点");
        }
        return false;
    }

    stop();

    m_stopping = false;
    m_lastErrorLine.clear();
    const QString dir = dataDir();
    QDir().mkpath(dir);
    m_configPath = dir + QStringLiteral("/config.json");

    QString buildError;
    const QByteArray config = buildConfig(node, settings, &buildError);
    if (config.isEmpty()) {
        if (error) {
            *error = buildError;
        }
        return false;
    }

    QFile file(m_configPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) {
            *error = QStringLiteral("无法写入配置文件：%1").arg(file.errorString());
        }
        return false;
    }
    file.write(config);
    file.close();

    const QFileInfo coreInfo(core);
    m_process = new QProcess(this);
    m_process->setProgram(core);
    m_process->setArguments({QStringLiteral("run"), QStringLiteral("-c"), m_configPath});
    m_process->setWorkingDirectory(coreInfo.absolutePath());
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // 指定资源目录，保证 geoip.dat / geosite.dat 一定能加载到。
    env.insert(QStringLiteral("XRAY_LOCATION_ASSET"), coreInfo.absolutePath());
    m_process->setProcessEnvironment(env);
#ifdef Q_OS_WIN
    m_process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
        args->startupInfo->dwFlags = STARTF_USESHOWWINDOW;
        args->startupInfo->wShowWindow = SW_HIDE;
    });
#endif
    connect(m_process, &QProcess::readyReadStandardError, this, [this]() { drainOutput(true); });
    connect(m_process, &QProcess::readyReadStandardOutput, this, [this]() { drainOutput(false); });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (m_stopping || m_starting) {
            return;
        }
        if (err == QProcess::FailedToStart) {
            emit failed(QStringLiteral("内核启动失败，可能是文件被拦截或架构不匹配"));
        }
    });
    connect(m_process, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus status) {
                Q_UNUSED(status)
                handleFinished(exitCode, static_cast<int>(status));
            });

    // 启动阶段先立个标记：此期间内核退出由 start() 自己转述，不再触发 stopped。
    m_starting = true;
    m_failedDuringStart = false;
    m_startMessage.clear();
    m_lastErrorLine.clear();

    m_process->start();
    // 内核是本地小进程，正常在百毫秒级完成加载；超时缩短到 4 秒，
    // 避免异常环境（杀软拦截等）把界面卡住更久。
    if (!m_process->waitForStarted(4000)) {
        m_starting = false;
        const QString message =
            QStringLiteral("内核进程启动超时：%1").arg(m_process->errorString());
        m_process->deleteLater();
        m_process = nullptr;
        m_pid = 0;
        if (error) {
            *error = message;
        }
        return false;
    }

    // 配置被内核拒绝时进程会立刻退出。这里等一小会儿把它抓出来，
    // 直接把「VLESS 明文不允许」这类原话交给调用方，而不是先报启动成功。
    // 等待窗口不宜过长：超时后配置错误仍会通过 finished 信号异步上报，不会漏报。
    bool exitedEarly = false;
    if (m_process) {
        exitedEarly = m_process->waitForFinished(300);
    }
    m_starting = false;

    if (exitedEarly || m_failedDuringStart || m_process == nullptr) {
        QString message = m_startMessage;
        if (message.isEmpty()) {
            message = m_lastErrorLine;
        }
        if (message.isEmpty()) {
            message = QStringLiteral("内核启动后被拒绝，请查看日志页的内核输出");
        }
        if (m_process) {
            m_process->deleteLater();
            m_process = nullptr;
        }
        m_pid = 0;
        if (error) {
            *error = message;
        }
        return false;
    }

    m_pid = static_cast<qint64>(m_process->processId());
    emit started();
    return true;
}

void XrayCore::stop()
{
    if (!m_process) {
        return;
    }
    m_stopping = true;
    QProcess *process = m_process;
    m_process = nullptr;
    m_pid = 0;
    disconnect(process, nullptr, this, nullptr);
    if (process->state() != QProcess::NotRunning) {
#ifdef Q_OS_WIN
        // Windows 下 terminate() 对没有窗口的控制台进程通常无效，只会让界面
        // 干等到超时。内核进程本身无状态，直接结束再短等待即可。
        process->kill();
        process->waitForFinished(800);
#else
        process->terminate();
        if (!process->waitForFinished(800)) {
            process->kill();
            process->waitForFinished(400);
        }
#endif
    }
    process->deleteLater();
}

void XrayCore::drainOutput(bool standardError)
{
    if (!m_process) {
        return;
    }
    const QByteArray chunk =
        standardError ? m_process->readAllStandardError() : m_process->readAllStandardOutput();
    if (chunk.isEmpty()) {
        return;
    }
    const QString text = QString::fromUtf8(chunk);
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("[\r\n]")),
                                        Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }
        // 记住内核给出的配置错误，进程异常退出时直接把原话转述给用户。
        if (trimmed.contains(QLatin1String("Failed to start"))
            || trimmed.contains(QLatin1String("prohibited"))
            || trimmed.contains(QLatin1String("invalid"))) {
            m_lastErrorLine = trimmed;
        }
        emit logLine(trimmed);
    }
}

void XrayCore::handleFinished(int exitCode, int exitStatus)
{
    Q_UNUSED(exitStatus)
    if (m_process) {
        drainOutput(true);
        drainOutput(false);
        m_process->deleteLater();
        m_process = nullptr;
    }
    m_pid = 0;
    const bool wasStopping = m_stopping;
    m_stopping = false;
    if (wasStopping) {
        emit stopped(exitCode, QStringLiteral("已停止"));
        return;
    }
    QString reason = exitCode == 0 ? QStringLiteral("内核已退出")
                                   : QStringLiteral("内核异常退出（代码 %1）").arg(exitCode);
    if (!m_lastErrorLine.isEmpty()) {
        reason = m_lastErrorLine;
    }
    if (m_starting) {
        // 启动阶段的退出由 start() 负责转述，这里只记录下来，避免重复报错。
        m_failedDuringStart = true;
        m_startMessage = reason;
        return;
    }
    emit stopped(exitCode, reason);
}
