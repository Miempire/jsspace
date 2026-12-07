#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>

/// 节点使用的协议。内核（Xray-core）只支持这些，其余协议在导入时会被跳过。
enum class ProxyProtocol {
    Vmess,
    Vless,
    Trojan,
    Shadowsocks,
    Socks5,
    Http,
};

/// 协议与配置键（vmess / vless / ...）之间的转换。
QString proxyProtocolKey(ProxyProtocol protocol);
ProxyProtocol proxyProtocolFromKey(const QString &key);
QString proxyProtocolLabel(ProxyProtocol protocol);
bool isProxyProtocolKey(const QString &key);

/// 地址是否为内网 / 回环 / 局域网域名。
/// 26.x 内核只允许 VLESS、Trojan 以明文连到这类地址，公网必须走 TLS。
bool isPrivateAddress(const QString &host);

/// 单个代理节点的完整描述。
///
/// 字段分成三组：
///  1. 基础信息：名称、地址、端口与协议自身的凭据；
///  2. 传输层：network / host / path / serviceName，决定用哪种隧道承载；
///  3. 安全层：tls / reality 相关参数。
/// 未使用到的字段保持空值，序列化时不会写入，避免污染配置文件。
struct ProxyNode
{
    QString id;                 ///< 本地唯一标识（UUID 字符串）
    QString name;               ///< 显示名（备注）
    ProxyProtocol protocol = ProxyProtocol::Vless;

    QString address;            ///< 服务器域名或 IP
    int port = 443;

    // --- 凭据 ---
    QString uuid;               ///< vmess / vless 的用户 ID
    int alterId = 0;            ///< vmess 的 alterId（新内核固定 0 即可）
    QString security;           ///< vmess 加密方式：auto / aes-128-gcm / ...
    QString flow;               ///< vless 流控：xtls-rprx-vision 等
    QString encryption;         ///< vless 加密：none
    QString password;           ///< trojan / ss / socks / http 的密码
    QString method;             ///< shadowsocks 加密方法
    QString username;           ///< socks / http 的用户名

    // --- 传输层 ---
    QString network = QStringLiteral("tcp"); ///< tcp / ws / grpc / httpupgrade / xhttp / h2 / kcp
    QString headerType;                      ///< tcp 伪装：none / http
    QString host;                            ///< ws / httpupgrade / xhttp 的 Host
    QString path;                            ///< ws / httpupgrade / xhttp 的路径
    QString serviceName;                     ///< grpc 服务名
    QString transportMode;                   ///< xhttp 的 mode（auto / packet-up / stream-up）

    // --- 安全层 ---
    QString securityType = QStringLiteral("none"); ///< none / tls / reality
    QString sni;                                   ///< TLS 的 serverName
    QString alpn;                                  ///< 逗号分隔，如 h2,http/1.1
    QString fingerprint;                           ///< uTLS 指纹：chrome / firefox / ...
    QString publicKey;                             ///< REALITY 公钥
    QString shortId;                               ///< REALITY shortId
    QString spiderX;                               ///< REALITY spiderX

    // --- 附加 ---
    bool udp = true;                ///< 是否转发 UDP
    qint64 latencyMs = -1;          ///< 最近一次测速结果，-1 表示未测
    QString subscriptionId;         ///< 来自哪个订阅，空则表示手动添加
    QString sourceUrl;              ///< 原始分享链接，便于导出

    bool isValid() const { return !address.isEmpty() && port > 0; }
    /// 人可读的协议名，用于列表展示。
    QString protocolLabel() const { return proxyProtocolLabel(protocol); }
    /// 「地址:端口」形式的短描述。
    QString endpoint() const;
    /// 复制一份并重新生成 id。
    ProxyNode cloneWithNewId() const;

    QJsonObject toJson() const;
    static ProxyNode fromJson(const QJsonObject &object);
};

/// 一条订阅记录。
struct ProxySubscription
{
    QString id;
    QString name;
    QString url;
    bool enabled = true;
    int intervalHours = 12;     ///< 自动更新的间隔，0 表示不自动更新
    qint64 lastUpdate = 0;      ///< 上次成功更新的毫秒时间戳
    QString lastStatus;         ///< 上次更新的结果描述
    qint64 upload = 0;          ///< 服务端返回的流量信息（字节），0 表示未知
    qint64 download = 0;
    qint64 total = 0;
    qint64 expire = 0;          ///< 到期时间（秒级时间戳），0 表示未知

    QJsonObject toJson() const;
    static ProxySubscription fromJson(const QJsonObject &object);
};

/// 内核与代理的整体设置。
struct ProxySettings
{
    // 内核
    bool mixedMode = true;      ///< HTTP 与 SOCKS 共用同一个端口
    int mixedPort = 10808;
    int socksPort = 10808;
    int httpPort = 10809;
    bool allowLan = false;      ///< 允许局域网内其它设备连接
    bool udp = true;            ///< 转发 UDP（需要节点支持）

    // DNS
    bool dnsEnabled = true;     ///< 是否由内核接管 DNS 解析
    QString dnsDomestic;        ///< 国内域名使用的 DNS（逗号/换行分隔）
    QString dnsForeign;         ///< 其它域名使用的 DNS（DoH/DoT/普通地址）
    QString dnsQueryStrategy = QStringLiteral("UseIP"); ///< UseIP / UseIPv4 / UseIPv6 / UseSystem
    bool dnsViaProxy = false;   ///< DNS 查询本身也走代理节点

    // 分流
    QString routingMode = QStringLiteral("bypass-lan"); ///< global / bypass-lan / bypass-cn / custom
    QString customDirect;                               ///< 自定义直连规则，一行一条
    bool bypassClientSite = true;                       ///< jsspace.xyz 始终直连，避免站点被代理影响

    // 系统代理
    bool enableSystemProxy = true;   ///< 内核启动时同时设置 Windows 系统代理
    QString bypassList;              ///< 系统代理绕过列表
    bool restoreOnExit = true;       ///< 退出客户端时还原系统代理

    // 其它
    bool autoStart = false;          ///< 客户端启动时自动拉起内核
    bool appProxy = true;            ///< 客户端自身网络请求也走本地代理
    bool subscriptionViaProxy = true;///< 拉取订阅时走本地代理
    bool autoUpdateSubscriptions = true;
    QString activeNodeId;            ///< 当前选中的节点

    QJsonObject toJson() const;
    static ProxySettings fromJson(const QJsonObject &object);

    /// 内核实际对外提供 HTTP / SOCKS 的端口。
    int httpListenPort() const { return mixedMode ? mixedPort : httpPort; }
    int socksListenPort() const { return mixedMode ? mixedPort : socksPort; }
};
