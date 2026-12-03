#include "server_edit_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QUuid>
#include <QVBoxLayout>

#include <iterator>

#include "proxy_link.h"
#include "proxy_ui.h"

namespace {

/// VMess 的加密方式（新内核里 alterId 固定 0，加密方式仍可指定）。
const char *kCiphers[] = {"auto", "aes-128-gcm", "chacha20-poly1305", "none", "zero"};

/// Shadowsocks 常用加密方法。
const char *kMethods[] = {"aes-256-gcm",
                          "aes-128-gcm",
                          "chacha20-ietf-poly1305",
                          "2022-blake3-aes-128-gcm",
                          "2022-blake3-aes-256-gcm",
                          "xchacha20-ietf-poly1305",
                          "none"};

/// uTLS 指纹。
const char *kFingerprints[] = {"chrome", "firefox", "safari", "ios", "android", "edge",
                               "randomized", "random"};

void addComboItems(QComboBox *combo, const char *const *items, int count)
{
    for (int i = 0; i < count; ++i) {
        const QString value = QString::fromLatin1(items[i]);
        combo->addItem(value, value);
    }
}

/// 按 data 值选中下拉项，找不到时保持原样。
void selectComboData(QComboBox *combo, const QString &value)
{
    if (value.isEmpty()) {
        return;
    }
    const int index = combo->findData(value);
    if (index >= 0) {
        combo->setCurrentIndex(index);
        return;
    }
    // 未知取值（例如节点里带了内核支持但界面没列出的算法）直接补进去。
    combo->addItem(value, value);
    combo->setCurrentIndex(combo->count() - 1);
}

} // namespace

ProxyNodeDialog::ProxyNodeDialog(QWidget *parent)
    : QDialog(parent)
{
    buildUi();
}

void ProxyNodeDialog::buildUi()
{
    setWindowTitle(QStringLiteral("节点设置"));
    setMinimumWidth(560);
    applyProxyTheme(this);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 16, 16, 16);
    outer->setSpacing(10);

    auto *topRow = new QHBoxLayout();
    auto *hint = new QLabel(QStringLiteral("支持直接粘贴 vmess:// vless:// trojan:// ss:// 链接自动填充"), this);
    hint->setObjectName(QStringLiteral("hint"));
    hint->setWordWrap(true);
    topRow->addWidget(hint, 1);
    auto *fromLink = new QPushButton(QStringLiteral("从链接填充…"), this);
    topRow->addWidget(fromLink);
    outer->addLayout(topRow);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    auto *content = new QWidget(scroll);
    m_form = new QFormLayout(content);
    m_form->setContentsMargins(4, 4, 8, 4);
    m_form->setSpacing(10);
    m_form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    auto addRow = [this](const QString &text, QWidget *field) {
        m_form->addRow(text, field);
        return field;
    };

    m_name = new QLineEdit(this);
    m_name->setPlaceholderText(QStringLiteral("例如：香港 01"));
    addRow(QStringLiteral("名称"), m_name);

    m_protocol = new QComboBox(this);
    m_protocol->addItem(QStringLiteral("VLESS"), static_cast<int>(ProxyProtocol::Vless));
    m_protocol->addItem(QStringLiteral("VMess"), static_cast<int>(ProxyProtocol::Vmess));
    m_protocol->addItem(QStringLiteral("Trojan"), static_cast<int>(ProxyProtocol::Trojan));
    m_protocol->addItem(QStringLiteral("Shadowsocks"), static_cast<int>(ProxyProtocol::Shadowsocks));
    m_protocol->addItem(QStringLiteral("SOCKS5"), static_cast<int>(ProxyProtocol::Socks5));
    m_protocol->addItem(QStringLiteral("HTTP"), static_cast<int>(ProxyProtocol::Http));
    addRow(QStringLiteral("协议"), m_protocol);

    m_address = new QLineEdit(this);
    m_address->setPlaceholderText(QStringLiteral("域名或 IP"));
    m_port = new QSpinBox(this);
    m_port->setRange(1, 65535);
    m_port->setValue(443);
    m_port->setMinimumWidth(100);
    auto *endpointRow = new QWidget(this);
    auto *endpointLayout = new QHBoxLayout(endpointRow);
    endpointLayout->setContentsMargins(0, 0, 0, 0);
    endpointLayout->setSpacing(8);
    endpointLayout->addWidget(m_address, 1);
    endpointLayout->addWidget(new QLabel(QStringLiteral("端口"), this));
    endpointLayout->addWidget(m_port);
    addRow(QStringLiteral("地址"), endpointRow);

    m_uuid = new QLineEdit(this);
    m_uuid->setPlaceholderText(QStringLiteral("用户 ID（UUID）"));
    addRow(QStringLiteral("用户 ID"), m_uuid);

    m_alterId = new QSpinBox(this);
    m_alterId->setRange(0, 65535);
    addRow(QStringLiteral("额外 ID"), m_alterId);

    m_cipher = new QComboBox(this);
    addComboItems(m_cipher, kCiphers, static_cast<int>(std::size(kCiphers)));
    addRow(QStringLiteral("加密方式"), m_cipher);

    m_flow = new QComboBox(this);
    m_flow->addItem(QStringLiteral("不使用流控"), QString());
    m_flow->addItem(QStringLiteral("xtls-rprx-vision"), QStringLiteral("xtls-rprx-vision"));
    addRow(QStringLiteral("流控"), m_flow);

    m_password = new QLineEdit(this);
    m_password->setPlaceholderText(QStringLiteral("Trojan / Shadowsocks / 上级代理密码"));
    addRow(QStringLiteral("密码"), m_password);

    m_method = new QComboBox(this);
    addComboItems(m_method, kMethods, static_cast<int>(std::size(kMethods)));
    addRow(QStringLiteral("加密方法"), m_method);

    m_username = new QLineEdit(this);
    m_username->setPlaceholderText(QStringLiteral("上级代理用户名，可留空"));
    addRow(QStringLiteral("用户名"), m_username);

    m_network = new QComboBox(this);
    m_network->addItem(QStringLiteral("TCP（raw）"), QStringLiteral("tcp"));
    m_network->addItem(QStringLiteral("WebSocket"), QStringLiteral("ws"));
    m_network->addItem(QStringLiteral("gRPC"), QStringLiteral("grpc"));
    m_network->addItem(QStringLiteral("HTTPUpgrade"), QStringLiteral("httpupgrade"));
    m_network->addItem(QStringLiteral("XHTTP"), QStringLiteral("xhttp"));
    m_network->addItem(QStringLiteral("mKCP"), QStringLiteral("kcp"));
    addRow(QStringLiteral("传输方式"), m_network);

    m_headerType = new QComboBox(this);
    m_headerType->addItem(QStringLiteral("无伪装"), QString());
    m_headerType->addItem(QStringLiteral("HTTP 伪装"), QStringLiteral("http"));
    addRow(QStringLiteral("TCP 伪装"), m_headerType);

    m_host = new QLineEdit(this);
    m_host->setPlaceholderText(QStringLiteral("WS / XHTTP 的 Host，可留空"));
    addRow(QStringLiteral("Host"), m_host);

    m_path = new QLineEdit(this);
    m_path->setPlaceholderText(QStringLiteral("/"));
    addRow(QStringLiteral("路径"), m_path);

    m_serviceName = new QLineEdit(this);
    m_serviceName->setPlaceholderText(QStringLiteral("gRPC 服务名"));
    addRow(QStringLiteral("服务名"), m_serviceName);

    m_transportMode = new QComboBox(this);
    m_transportMode->addItem(QStringLiteral("auto"), QStringLiteral("auto"));
    m_transportMode->addItem(QStringLiteral("packet-up"), QStringLiteral("packet-up"));
    m_transportMode->addItem(QStringLiteral("stream-up"), QStringLiteral("stream-up"));
    addRow(QStringLiteral("XHTTP 模式"), m_transportMode);

    m_securityType = new QComboBox(this);
    m_securityType->addItem(QStringLiteral("无（明文）"), QStringLiteral("none"));
    m_securityType->addItem(QStringLiteral("TLS"), QStringLiteral("tls"));
    m_securityType->addItem(QStringLiteral("REALITY"), QStringLiteral("reality"));
    addRow(QStringLiteral("安全层"), m_securityType);

    m_sni = new QLineEdit(this);
    m_sni->setPlaceholderText(QStringLiteral("TLS 的 serverName / SNI"));
    addRow(QStringLiteral("SNI"), m_sni);

    m_alpn = new QLineEdit(this);
    m_alpn->setPlaceholderText(QStringLiteral("h2,http/1.1"));
    addRow(QStringLiteral("ALPN"), m_alpn);

    m_fingerprint = new QComboBox(this);
    addComboItems(m_fingerprint, kFingerprints, static_cast<int>(std::size(kFingerprints)));
    addRow(QStringLiteral("指纹"), m_fingerprint);

    m_publicKey = new QLineEdit(this);
    m_publicKey->setPlaceholderText(QStringLiteral("REALITY 公钥（pbk）"));
    addRow(QStringLiteral("公钥"), m_publicKey);

    m_shortId = new QLineEdit(this);
    m_shortId->setPlaceholderText(QStringLiteral("REALITY shortId（sid）"));
    addRow(QStringLiteral("ShortId"), m_shortId);

    m_spiderX = new QLineEdit(this);
    m_spiderX->setPlaceholderText(QStringLiteral("/"));
    addRow(QStringLiteral("SpiderX"), m_spiderX);

    m_udp = new QCheckBox(QStringLiteral("转发 UDP（节点支持时建议开启）"), this);
    m_udp->setChecked(true);
    addRow(QStringLiteral("UDP"), m_udp);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto *cancel = new QPushButton(QStringLiteral("取消"), this);
    auto *confirm = new QPushButton(QStringLiteral("保存"), this);
    confirm->setObjectName(QStringLiteral("primary"));
    confirm->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addWidget(confirm);
    outer->addLayout(buttons);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(confirm, &QPushButton::clicked, this, &ProxyNodeDialog::accept);
    connect(fromLink, &QPushButton::clicked, this, &ProxyNodeDialog::fillFromLink);
    connect(m_protocol, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { updateVisibility(); });
    connect(m_network, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { updateVisibility(); });
    connect(m_securityType, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { updateVisibility(); });

    applyNodeToUi(ProxyNode());
    updateVisibility();
}

void ProxyNodeDialog::showRow(QWidget *field, bool visible)
{
    if (!field) {
        return;
    }
    field->setVisible(visible);
    if (m_form) {
        QWidget *label = m_form->labelForField(field);
        if (label) {
            label->setVisible(visible);
        }
    }
}

void ProxyNodeDialog::updateVisibility()
{
    const auto protocol = static_cast<ProxyProtocol>(m_protocol->currentData().toInt());
    const bool isVmess = protocol == ProxyProtocol::Vmess;
    const bool isVless = protocol == ProxyProtocol::Vless;
    const bool isTrojan = protocol == ProxyProtocol::Trojan;
    const bool isShadowsocks = protocol == ProxyProtocol::Shadowsocks;
    const bool isUpstream =
        protocol == ProxyProtocol::Socks5 || protocol == ProxyProtocol::Http;

    showRow(m_uuid, isVmess || isVless);
    showRow(m_alterId, isVmess);
    showRow(m_cipher, isVmess);
    showRow(m_flow, isVless);
    showRow(m_password, isTrojan || isShadowsocks || isUpstream);
    showRow(m_method, isShadowsocks);
    showRow(m_username, isUpstream);

    const QString network = m_network->currentData().toString();
    const bool usesHost = network == QStringLiteral("ws")
                          || network == QStringLiteral("httpupgrade")
                          || network == QStringLiteral("xhttp");
    showRow(m_headerType, network == QStringLiteral("tcp"));
    showRow(m_host, usesHost);
    showRow(m_path, usesHost);
    showRow(m_serviceName, network == QStringLiteral("grpc"));
    showRow(m_transportMode, network == QStringLiteral("xhttp"));

    const QString security = m_securityType->currentData().toString();
    const bool usesTls = security == QStringLiteral("tls")
                         || security == QStringLiteral("reality");
    const bool usesReality = security == QStringLiteral("reality");
    showRow(m_sni, usesTls);
    showRow(m_alpn, security == QStringLiteral("tls"));
    showRow(m_fingerprint, usesTls);
    showRow(m_publicKey, usesReality);
    showRow(m_shortId, usesReality);
    showRow(m_spiderX, usesReality);
}

void ProxyNodeDialog::applyNodeToUi(const ProxyNode &node)
{
    m_id = node.id;
    m_sourceUrl = node.sourceUrl;

    m_name->setText(node.name);
    const int protocolIndex = m_protocol->findData(static_cast<int>(node.protocol));
    m_protocol->setCurrentIndex(protocolIndex >= 0 ? protocolIndex : 0);
    m_address->setText(node.address);
    m_port->setValue(node.port > 0 ? node.port : 443);
    m_uuid->setText(node.uuid);
    m_alterId->setValue(node.alterId);
    selectComboData(m_cipher, node.security.isEmpty() ? QStringLiteral("auto") : node.security);
    selectComboData(m_flow, node.flow.isEmpty() ? QString() : node.flow);
    m_password->setText(node.password);
    selectComboData(m_method,
                    node.method.isEmpty() ? QStringLiteral("aes-256-gcm") : node.method);
    m_username->setText(node.username);
    selectComboData(m_network,
                    node.network.isEmpty() ? QStringLiteral("tcp") : node.network);
    selectComboData(m_headerType, node.headerType);
    m_host->setText(node.host);
    m_path->setText(node.path);
    m_serviceName->setText(node.serviceName);
    selectComboData(m_transportMode,
                    node.transportMode.isEmpty() ? QStringLiteral("auto") : node.transportMode);
    selectComboData(m_securityType,
                    node.securityType.isEmpty() ? QStringLiteral("none") : node.securityType);
    m_sni->setText(node.sni);
    m_alpn->setText(node.alpn);
    selectComboData(m_fingerprint,
                    node.fingerprint.isEmpty() ? QStringLiteral("chrome") : node.fingerprint);
    m_publicKey->setText(node.publicKey);
    m_shortId->setText(node.shortId);
    m_spiderX->setText(node.spiderX);
    m_udp->setChecked(node.udp);

    updateVisibility();
}

ProxyNode ProxyNodeDialog::node() const
{
    ProxyNode result;
    result.id = m_id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : m_id;
    result.name = m_name->text().trimmed();
    result.protocol = static_cast<ProxyProtocol>(m_protocol->currentData().toInt());
    result.address = m_address->text().trimmed();
    result.port = m_port->value();
    result.uuid = m_uuid->text().trimmed();
    result.alterId = m_alterId->value();
    result.security = m_cipher->currentData().toString();
    result.flow = m_flow->currentData().toString();
    result.password = m_password->text();
    result.method = m_method->currentData().toString();
    result.username = m_username->text().trimmed();
    result.network = m_network->currentData().toString();
    result.headerType = m_headerType->currentData().toString();
    result.host = m_host->text().trimmed();
    result.path = m_path->text().trimmed();
    result.serviceName = m_serviceName->text().trimmed();
    result.transportMode = m_transportMode->currentData().toString();
    result.securityType = m_securityType->currentData().toString();
    result.sni = m_sni->text().trimmed();
    result.alpn = m_alpn->text().trimmed();
    result.fingerprint = m_fingerprint->currentData().toString();
    result.publicKey = m_publicKey->text().trimmed();
    result.shortId = m_shortId->text().trimmed();
    result.spiderX = m_spiderX->text().trimmed();
    result.udp = m_udp->isChecked();
    result.sourceUrl = m_sourceUrl;
    if (result.protocol == ProxyProtocol::Vless) {
        result.encryption = QStringLiteral("none");
    }
    if (result.name.isEmpty()) {
        result.name = result.endpoint();
    }
    return result;
}

void ProxyNodeDialog::setNode(const ProxyNode &node)
{
    applyNodeToUi(node);
}

void ProxyNodeDialog::fillFromLink()
{
    bool ok = false;
    const QString text = QInputDialog::getMultiLineText(
        this, QStringLiteral("从分享链接填充"),
        QStringLiteral("粘贴一条分享链接（vmess / vless / trojan / ss / socks / http）："),
        QString(), &ok);
    if (!ok || text.trimmed().isEmpty()) {
        return;
    }
    QString error;
    const ProxyNode parsed = parseProxyLink(text.trimmed(), &error);
    if (!parsed.isValid()) {
        QMessageBox::warning(this, QStringLiteral("无法解析"),
                             error.isEmpty() ? QStringLiteral("链接格式无法识别") : error);
        return;
    }
    const QString keepName = m_name->text().trimmed();
    applyNodeToUi(parsed);
    // 手动填过的名称优先保留。
    if (!keepName.isEmpty()) {
        m_name->setText(keepName);
    }
}

void ProxyNodeDialog::accept()
{
    if (m_address->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("缺少地址"),
                             QStringLiteral("请填写服务器地址。"));
        m_address->setFocus();
        return;
    }
    const ProxyProtocol protocol = static_cast<ProxyProtocol>(m_protocol->currentData().toInt());
    if ((protocol == ProxyProtocol::Vmess || protocol == ProxyProtocol::Vless)
        && m_uuid->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("缺少用户 ID"),
                             QStringLiteral("VMess / VLESS 必须填写用户 ID（UUID）。"));
        m_uuid->setFocus();
        return;
    }
    if ((protocol == ProxyProtocol::Trojan || protocol == ProxyProtocol::Shadowsocks)
        && m_password->text().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("缺少密码"),
                             QStringLiteral("该协议必须填写密码。"));
        m_password->setFocus();
        return;
    }
    if (m_securityType->currentData().toString() == QStringLiteral("reality")
        && m_publicKey->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("缺少公钥"),
                             QStringLiteral("REALITY 节点必须填写公钥（pbk）。"));
        m_publicKey->setFocus();
        return;
    }
    // 26.x 内核只放行内网地址的明文 VLESS/Trojan，公网必须 TLS/REALITY。
    if ((protocol == ProxyProtocol::Vless || protocol == ProxyProtocol::Trojan)
        && m_securityType->currentData().toString() == QStringLiteral("none")
        && !isPrivateAddress(m_address->text().trimmed())) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("明文连接会被内核拒绝"),
            QStringLiteral("新版 Xray 内核不允许 %1 以明文连接公网地址。\n\n"
                           "建议把「安全层」改成 TLS 或 REALITY；确定仍要保存这个节点吗？")
                .arg(proxyProtocolLabel(protocol)));
        if (answer != QMessageBox::Yes) {
            m_securityType->setFocus();
            return;
        }
    }
    QDialog::accept();
}
