#include "proxy_settings_dialog.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QColor>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFont>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTableWidget>
#include <QTabWidget>
#include <QTime>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#include "proxy_link.h"
#include "proxy_service.h"
#include "proxy_ui.h"
#include "server_edit_dialog.h"
#include "system_proxy.h"
#include "xray_core.h"

namespace {

QString formatLatency(qint64 milliseconds)
{
    if (milliseconds < 0) {
        return QStringLiteral("—");
    }
    return QStringLiteral("%1 ms").arg(milliseconds);
}

QString formatBytes(qint64 bytes)
{
    if (bytes <= 0) {
        return QStringLiteral("—");
    }
    static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    int index = 0;
    while (value >= 1024.0 && index < 4) {
        value /= 1024.0;
        ++index;
    }
    return QStringLiteral("%1 %2")
        .arg(value, 0, 'f', value < 10.0 ? 1 : 0)
        .arg(QString::fromLatin1(units[index]));
}

QString formatTime(qint64 milliseconds)
{
    if (milliseconds <= 0) {
        return QStringLiteral("从未更新");
    }
    return QDateTime::fromMSecsSinceEpoch(milliseconds).toString(QStringLiteral("MM-dd HH:mm"));
}

QString formatExpire(qint64 seconds)
{
    if (seconds <= 0) {
        return QString();
    }
    return QDateTime::fromSecsSinceEpoch(seconds).toString(QStringLiteral("yyyy-MM-dd"));
}

/// 传输方式的短标签，表格里一眼能看出节点类型。
QString networkLabel(const ProxyNode &node)
{
    const QString network = node.network.toLower();
    QString label;
    if (network.isEmpty() || network == QStringLiteral("tcp")) {
        label = node.headerType.compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0
                    ? QStringLiteral("TCP·HTTP")
                    : QStringLiteral("TCP");
    } else if (network == QStringLiteral("ws")) {
        label = QStringLiteral("WS");
    } else if (network == QStringLiteral("grpc")) {
        label = QStringLiteral("gRPC");
    } else if (network == QStringLiteral("httpupgrade")) {
        label = QStringLiteral("HTTPUpgrade");
    } else if (network == QStringLiteral("xhttp") || network == QStringLiteral("h2")
               || network == QStringLiteral("splithttp")) {
        label = QStringLiteral("XHTTP");
    } else if (network == QStringLiteral("kcp")) {
        label = QStringLiteral("mKCP");
    } else {
        label = network.toUpper();
    }
    return label;
}

QString securityLabel(const ProxyNode &node)
{
    const QString security = node.securityType.toLower();
    if (security == QStringLiteral("tls")) {
        return QStringLiteral("TLS");
    }
    if (security == QStringLiteral("reality")) {
        return QStringLiteral("REALITY");
    }
    return QStringLiteral("—");
}

/// 节点来自哪条订阅；手动添加的显示「手动」。
QString sourceLabel(ProxyStore *store, const ProxyNode &node)
{
    if (node.subscriptionId.isEmpty()) {
        return QStringLiteral("手动");
    }
    if (store) {
        for (const ProxySubscription &subscription : store->subscriptions()) {
            if (subscription.id == node.subscriptionId) {
                return subscription.name.isEmpty() ? QStringLiteral("订阅") : subscription.name;
            }
        }
    }
    return QStringLiteral("订阅");
}

/// 订阅的添加/编辑小窗口。
class SubscriptionEditor : public QDialog
{
public:
    explicit SubscriptionEditor(const ProxySubscription &subscription, QWidget *parent = nullptr)
        : QDialog(parent)
        , m_subscription(subscription)
    {
        setWindowTitle(subscription.id.isEmpty() ? QStringLiteral("添加订阅")
                                                 : QStringLiteral("编辑订阅"));
        setMinimumWidth(560);
        applyProxyTheme(this);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 16, 16, 16);
        layout->setSpacing(12);

        auto *form = new QFormLayout();
        form->setSpacing(10);

        m_name = new QLineEdit(subscription.name, this);
        m_name->setPlaceholderText(QStringLiteral("例如：机场 A"));
        form->addRow(QStringLiteral("名称"), m_name);

        m_url = new QLineEdit(subscription.url, this);
        m_url->setPlaceholderText(
            QStringLiteral("https://example.com/api/v1/client/subscribe?token=..."));
        form->addRow(QStringLiteral("订阅地址"), m_url);

        m_interval = new QSpinBox(this);
        m_interval->setRange(0, 168);
        m_interval->setValue(subscription.intervalHours);
        m_interval->setSuffix(QStringLiteral(" 小时"));
        m_interval->setSpecialValueText(QStringLiteral("不自动更新"));
        form->addRow(QStringLiteral("更新间隔"), m_interval);

        m_enabled = new QCheckBox(QStringLiteral("启用这条订阅"), this);
        m_enabled->setChecked(subscription.enabled);
        form->addRow(QString(), m_enabled);

        layout->addLayout(form);

        auto *hint = new QLabel(
            QStringLiteral("订阅内容支持 Base64 编码的链接列表、明文链接列表，"
                           "以及本程序导出的 JSON。"),
            this);
        hint->setObjectName(QStringLiteral("hint"));
        hint->setWordWrap(true);
        layout->addWidget(hint);

        auto *buttons = new QHBoxLayout();
        buttons->addStretch(1);
        auto *cancel = new QPushButton(QStringLiteral("取消"), this);
        auto *confirm = new QPushButton(QStringLiteral("保存"), this);
        confirm->setObjectName(QStringLiteral("primary"));
        confirm->setDefault(true);
        buttons->addWidget(cancel);
        buttons->addWidget(confirm);
        layout->addLayout(buttons);

        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(confirm, &QPushButton::clicked, this, [this]() {
            if (m_url->text().trimmed().isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("缺少地址"),
                                     QStringLiteral("请填写订阅地址。"));
                m_url->setFocus();
                return;
            }
            QDialog::accept();
        });
    }

    ProxySubscription result() const
    {
        ProxySubscription subscription = m_subscription;
        if (subscription.id.isEmpty()) {
            subscription.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        subscription.name = m_name->text().trimmed();
        subscription.url = m_url->text().trimmed();
        subscription.intervalHours = m_interval->value();
        subscription.enabled = m_enabled->isChecked();
        return subscription;
    }

private:
    ProxySubscription m_subscription;
    QLineEdit *m_name = nullptr;
    QLineEdit *m_url = nullptr;
    QSpinBox *m_interval = nullptr;
    QCheckBox *m_enabled = nullptr;
};

} // namespace

ProxySettingsDialog::ProxySettingsDialog(ProxyService *service, QWidget *parent)
    : QDialog(parent)
    , m_service(service)
{
    setWindowTitle(QStringLiteral("代理设置"));
    applyProxyTheme(this);
    resize(920, 680);
    setMinimumSize(760, 560);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 16, 16, 16);
    outer->setSpacing(10);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(buildServerTab(), QStringLiteral("服务器"));
    m_tabs->addTab(buildSubscriptionTab(), QStringLiteral("订阅"));
    m_tabs->addTab(buildProxyTab(), QStringLiteral("代理"));
    m_tabs->addTab(buildLogTab(), QStringLiteral("日志"));
    outer->addWidget(m_tabs, 1);
    outer->addWidget(buildBottomBar());

    loadSettingsToUi();
    refreshServerTable();
    refreshSubscriptionTable();
    refreshCoreInfo();
    updateStatus();
    updateLatencyButtons();

    if (m_service) {
        connect(m_service, &ProxyService::stateChanged, this, [this](bool) { updateStatus(); });
        connect(m_service, &ProxyService::systemProxyChanged, this,
                [this](bool) { updateStatus(); });
        connect(m_service, &ProxyService::activeNodeChanged, this,
                [this](const QString &) {
                    refreshServerTable();
                    updateStatus();
                });
        // 节点与订阅的增删改由存储层发出信号，界面据此刷新表格。
        connect(m_service->store(), &ProxyStore::nodesChanged, this, [this]() {
            refreshServerTable(selectedNodeId());
            updateStatus();
        });
        connect(m_service->store(), &ProxyStore::subscriptionsChanged, this, [this]() {
            refreshSubscriptionTable(selectedSubscriptionId());
        });
        connect(m_service, &ProxyService::logLine, this, &ProxySettingsDialog::appendLog);
        // 事件（启停、切节点、订阅、错误）都通过 logLine 统一进来，这里不重复追加。
        connect(m_service, &ProxyService::subscriptionFinished, this,
                [this](const QString &, bool ok, const QString &) {
                    if (ok) {
                        refreshSubscriptionTable(selectedSubscriptionId());
                    }
                });
        // 测速结果只改对应那一格，不重排表格。
        connect(m_service, &ProxyService::latencyMeasured, this,
                [this](const QString &nodeId, qint64 milliseconds) {
                    updateLatencyCell(nodeId, milliseconds);
                });
        connect(m_service, &ProxyService::latencyBatchFinished, this, [this]() {
            m_latencyTotal = 0;
            m_latencyDone = 0;
            updateLatencyButtons();
            refreshServerTable(selectedNodeId());
            appendNote(QStringLiteral("测速完成"));
        });
        if (m_logView) {
            const QStringList history = m_service->logHistory();
            if (!history.isEmpty()) {
                m_logView->setPlainText(history.join(QLatin1Char('\n')));
            }
        }
    }
}

// ------------------------------------------------------------------ 服务器页

QWidget *ProxySettingsDialog::buildServerTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(10);

    m_serverSummary = new QLabel(page);
    m_serverSummary->setObjectName(QStringLiteral("hint"));
    m_serverSummary->setWordWrap(true);
    layout->addWidget(m_serverSummary);

    m_serverTable = new QTableWidget(0, 7, page);
    m_serverTable->setHorizontalHeaderLabels(
        {QStringLiteral("名称"), QStringLiteral("协议"), QStringLiteral("传输"),
         QStringLiteral("安全"), QStringLiteral("地址"), QStringLiteral("延迟"),
         QStringLiteral("来源")});
    m_serverTable->verticalHeader()->setVisible(false);
    m_serverTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_serverTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_serverTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_serverTable->setAlternatingRowColors(true);
    m_serverTable->setWordWrap(false);
    // 列宽按内容撑开；内容超宽时自动出现横向滚动条，不再把列压扁。
    m_serverTable->setTextElideMode(Qt::ElideNone);
    m_serverTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_serverTable->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_serverTable->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    for (int column = 0; column < m_serverTable->columnCount(); ++column) {
        m_serverTable->horizontalHeader()->setSectionResizeMode(
            column, QHeaderView::ResizeToContents);
    }
    m_serverTable->horizontalHeader()->setMinimumSectionSize(64);
    m_serverTable->horizontalHeader()->setStretchLastSection(false);
    // 延迟列固定宽度：测速时文本在「—」和「123 ms」之间跳，
    // 若用 ResizeToContents 会每次都重算整列宽度，行多时非常卡。
    m_serverTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Fixed);
    m_serverTable->setColumnWidth(5, 92);
    layout->addWidget(m_serverTable, 1);

    auto *row1 = new QHBoxLayout();
    auto *addBtn = new QPushButton(QStringLiteral("添加节点"), page);
    addBtn->setObjectName(QStringLiteral("primary"));
    auto *editBtn = new QPushButton(QStringLiteral("编辑"), page);
    auto *removeBtn = new QPushButton(QStringLiteral("删除"), page);
    removeBtn->setObjectName(QStringLiteral("danger"));
    auto *currentBtn = new QPushButton(QStringLiteral("设为当前"), page);
    m_testButton = new QPushButton(QStringLiteral("测速"), page);
    m_testAllButton = new QPushButton(QStringLiteral("全部测速"), page);
    row1->addWidget(addBtn);
    row1->addWidget(editBtn);
    row1->addWidget(removeBtn);
    row1->addWidget(currentBtn);
    row1->addSpacing(12);
    row1->addWidget(m_testButton);
    row1->addWidget(m_testAllButton);
    row1->addStretch(1);
    layout->addLayout(row1);

    auto *row2 = new QHBoxLayout();
    auto *importBtn = new QPushButton(QStringLiteral("导入链接…"), page);
    auto *importFileBtn = new QPushButton(QStringLiteral("从文件导入…"), page);
    auto *clipboardBtn = new QPushButton(QStringLiteral("从剪贴板导入"), page);
    auto *exportBtn = new QPushButton(QStringLiteral("导出链接…"), page);
    row2->addWidget(importBtn);
    row2->addWidget(importFileBtn);
    row2->addWidget(clipboardBtn);
    row2->addWidget(exportBtn);
    row2->addStretch(1);
    layout->addLayout(row2);

    connect(addBtn, &QPushButton::clicked, this, &ProxySettingsDialog::addServer);
    connect(editBtn, &QPushButton::clicked, this, &ProxySettingsDialog::editServer);
    connect(removeBtn, &QPushButton::clicked, this, &ProxySettingsDialog::removeServer);
    connect(currentBtn, &QPushButton::clicked, this, &ProxySettingsDialog::setCurrentServer);
    connect(m_testButton, &QPushButton::clicked, this, &ProxySettingsDialog::testSelected);
    connect(m_testAllButton, &QPushButton::clicked, this, &ProxySettingsDialog::testAll);
    connect(importBtn, &QPushButton::clicked, this, &ProxySettingsDialog::importLinks);
    connect(importFileBtn, &QPushButton::clicked, this, &ProxySettingsDialog::importFile);
    connect(clipboardBtn, &QPushButton::clicked, this, &ProxySettingsDialog::importClipboard);
    connect(exportBtn, &QPushButton::clicked, this, &ProxySettingsDialog::exportLinks);
    connect(m_serverTable, &QTableWidget::cellDoubleClicked, this,
            [this](int, int) { editServer(); });

    return page;
}

// -------------------------------------------------------------------- 订阅页

QWidget *ProxySettingsDialog::buildSubscriptionTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(10);

    m_subscriptionSummary = new QLabel(page);
    m_subscriptionSummary->setObjectName(QStringLiteral("hint"));
    m_subscriptionSummary->setWordWrap(true);
    layout->addWidget(m_subscriptionSummary);

    m_subscriptionTable = new QTableWidget(0, 5, page);
    m_subscriptionTable->setHorizontalHeaderLabels(
        {QStringLiteral("名称"), QStringLiteral("节点数"), QStringLiteral("上次更新"),
         QStringLiteral("流量"), QStringLiteral("状态")});
    m_subscriptionTable->verticalHeader()->setVisible(false);
    m_subscriptionTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_subscriptionTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_subscriptionTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_subscriptionTable->setAlternatingRowColors(true);
    m_subscriptionTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_subscriptionTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_subscriptionTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_subscriptionTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_subscriptionTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    layout->addWidget(m_subscriptionTable, 1);

    auto *row = new QHBoxLayout();
    auto *addBtn = new QPushButton(QStringLiteral("添加订阅"), page);
    addBtn->setObjectName(QStringLiteral("primary"));
    auto *editBtn = new QPushButton(QStringLiteral("编辑"), page);
    auto *removeBtn = new QPushButton(QStringLiteral("删除"), page);
    removeBtn->setObjectName(QStringLiteral("danger"));
    auto *updateBtn = new QPushButton(QStringLiteral("立即更新"), page);
    auto *updateAllBtn = new QPushButton(QStringLiteral("全部更新"), page);
    row->addWidget(addBtn);
    row->addWidget(editBtn);
    row->addWidget(removeBtn);
    row->addSpacing(12);
    row->addWidget(updateBtn);
    row->addWidget(updateAllBtn);
    row->addStretch(1);
    layout->addLayout(row);

    m_autoUpdateSubs = new QCheckBox(QStringLiteral("按各订阅的间隔自动更新"), page);
    layout->addWidget(m_autoUpdateSubs);

    connect(addBtn, &QPushButton::clicked, this, &ProxySettingsDialog::addSubscription);
    connect(editBtn, &QPushButton::clicked, this, &ProxySettingsDialog::editSubscription);
    connect(removeBtn, &QPushButton::clicked, this, &ProxySettingsDialog::removeSubscription);
    connect(updateBtn, &QPushButton::clicked, this,
            &ProxySettingsDialog::updateSelectedSubscription);
    connect(updateAllBtn, &QPushButton::clicked, this, [this]() {
        if (m_service) {
            m_service->updateAllSubscriptions();
            appendNote(QStringLiteral("正在更新全部订阅…"));
        }
    });
    connect(m_subscriptionTable, &QTableWidget::cellDoubleClicked, this,
            [this](int, int) { editSubscription(); });

    return page;
}

// -------------------------------------------------------------------- 设置页

QWidget *ProxySettingsDialog::buildProxyTab()
{
    auto *page = new QWidget(this);
    auto *outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);

    auto *scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(12, 8, 12, 12);
    layout->setSpacing(12);
    scroll->setWidget(content);
    outer->addWidget(scroll);

    // ---- 本地代理 ----
    auto *localGroup = new QGroupBox(QStringLiteral("本地代理"), content);
    auto *localLayout = new QVBoxLayout(localGroup);
    localLayout->setSpacing(8);

    m_mixedMode = new QCheckBox(QStringLiteral("HTTP 与 SOCKS 共用同一端口（混合模式）"), localGroup);
    localLayout->addWidget(m_mixedMode);

    auto *portForm = new QFormLayout();
    portForm->setSpacing(8);
    m_mixedPort = new QSpinBox(localGroup);
    m_mixedPort->setRange(1, 65535);
    portForm->addRow(QStringLiteral("混合端口"), m_mixedPort);
    m_socksPort = new QSpinBox(localGroup);
    m_socksPort->setRange(1, 65535);
    portForm->addRow(QStringLiteral("SOCKS 端口"), m_socksPort);
    m_httpPort = new QSpinBox(localGroup);
    m_httpPort->setRange(1, 65535);
    portForm->addRow(QStringLiteral("HTTP 端口"), m_httpPort);
    localLayout->addLayout(portForm);

    auto *flagRow = new QHBoxLayout();
    m_allowLan = new QCheckBox(QStringLiteral("允许局域网其它设备连接"), localGroup);
    m_udp = new QCheckBox(QStringLiteral("转发 UDP"), localGroup);
    flagRow->addWidget(m_allowLan);
    flagRow->addWidget(m_udp);
    flagRow->addStretch(1);
    localLayout->addLayout(flagRow);

    m_portHint = new QLabel(localGroup);
    m_portHint->setObjectName(QStringLiteral("hint"));
    m_portHint->setWordWrap(true);
    localLayout->addWidget(m_portHint);
    layout->addWidget(localGroup);

    // ---- 系统代理 ----
    auto *systemGroup = new QGroupBox(QStringLiteral("Windows 系统代理"), content);
    auto *systemLayout = new QVBoxLayout(systemGroup);
    systemLayout->setSpacing(8);

    m_enableSystemProxy =
        new QCheckBox(QStringLiteral("开启代理时自动设置 Windows 系统代理"), systemGroup);
    systemLayout->addWidget(m_enableSystemProxy);

    auto *bypassRow = new QHBoxLayout();
    m_bypassList = new QLineEdit(systemGroup);
    m_bypassList->setPlaceholderText(QStringLiteral("<local>;127.*;10.*;192.168.*"));
    auto *resetBypass = new QPushButton(QStringLiteral("恢复默认"), systemGroup);
    bypassRow->addWidget(new QLabel(QStringLiteral("绕过列表"), systemGroup));
    bypassRow->addWidget(m_bypassList, 1);
    bypassRow->addWidget(resetBypass);
    systemLayout->addLayout(bypassRow);

    m_restoreOnExit = new QCheckBox(QStringLiteral("退出客户端时还原系统代理"), systemGroup);
    m_restoreOnExit->setChecked(true);
    systemLayout->addWidget(m_restoreOnExit);

    auto *systemHint = new QLabel(
        QStringLiteral("系统代理指向 127.0.0.1 的 HTTP 端口，浏览器、"
                       "Chromium/CEF 客户端与大多数桌面程序会立即生效；关闭代理时自动还原。"),
        systemGroup);
    systemHint->setObjectName(QStringLiteral("hint"));
    systemHint->setWordWrap(true);
    systemLayout->addWidget(systemHint);
    layout->addWidget(systemGroup);

    // ---- 分流 ----
    auto *routingGroup = new QGroupBox(QStringLiteral("分流"), content);
    auto *routingLayout = new QVBoxLayout(routingGroup);
    routingLayout->setSpacing(8);

    m_routingMode = new QComboBox(routingGroup);
    m_routingMode->addItem(QStringLiteral("全局代理（所有流量都走节点）"),
                           QStringLiteral("global"));
    m_routingMode->addItem(QStringLiteral("绕过局域网（内网与本机直连）"),
                           QStringLiteral("bypass-lan"));
    m_routingMode->addItem(QStringLiteral("大陆直连，其余走代理"), QStringLiteral("bypass-cn"));
    m_routingMode->addItem(QStringLiteral("自定义直连清单"), QStringLiteral("custom"));
    routingLayout->addWidget(m_routingMode);

    m_customDirect = new QPlainTextEdit(routingGroup);
    m_customDirect->setPlaceholderText(
        QStringLiteral("每行一条，例如：\nqq.com\ngeosite:cn\ngeoip:cn\n192.168.0.0/16"));
    m_customDirect->setMinimumHeight(88);
    routingLayout->addWidget(m_customDirect);

    auto *routingHint = new QLabel(
        QStringLiteral("「大陆直连」需要 geoip.dat / geosite.dat，"
                       "安装包里已随内核一起提供。"),
        routingGroup);
    routingHint->setObjectName(QStringLiteral("hint"));
    routingHint->setWordWrap(true);
    routingLayout->addWidget(routingHint);
    layout->addWidget(routingGroup);

    // ---- DNS ----
    auto *dnsGroup = new QGroupBox(QStringLiteral("DNS"), content);
    auto *dnsLayout = new QVBoxLayout(dnsGroup);
    dnsLayout->setSpacing(8);

    m_dnsEnabled = new QCheckBox(QStringLiteral("由内核接管 DNS 解析（推荐，带缓存与分流）"), dnsGroup);
    dnsLayout->addWidget(m_dnsEnabled);

    auto *dnsForm = new QFormLayout();
    dnsForm->setSpacing(8);
    m_dnsDomestic = new QLineEdit(dnsGroup);
    m_dnsDomestic->setPlaceholderText(QStringLiteral("223.5.5.5, 119.29.29.29"));
    dnsForm->addRow(QStringLiteral("国内域名 DNS"), m_dnsDomestic);
    m_dnsForeign = new QLineEdit(dnsGroup);
    m_dnsForeign->setPlaceholderText(
        QStringLiteral("https://1.1.1.1/dns-query, https://dns.google/dns-query"));
    dnsForm->addRow(QStringLiteral("其它域名 DNS"), m_dnsForeign);
    m_dnsStrategy = new QComboBox(dnsGroup);
    m_dnsStrategy->addItem(QStringLiteral("IPv4 与 IPv6（UseIP）"), QStringLiteral("UseIP"));
    m_dnsStrategy->addItem(QStringLiteral("仅 IPv4（UseIPv4）"), QStringLiteral("UseIPv4"));
    m_dnsStrategy->addItem(QStringLiteral("仅 IPv6（UseIPv6）"), QStringLiteral("UseIPv6"));
    m_dnsStrategy->addItem(QStringLiteral("跟随系统（UseSystem）"), QStringLiteral("UseSystem"));
    dnsForm->addRow(QStringLiteral("查询策略"), m_dnsStrategy);
    dnsLayout->addLayout(dnsForm);

    m_dnsViaProxy =
        new QCheckBox(QStringLiteral("DNS 查询也走代理节点（防污染，解析稍慢）"), dnsGroup);
    dnsLayout->addWidget(m_dnsViaProxy);

    auto *dnsHint = new QLabel(
        QStringLiteral("多个地址用逗号分隔；https:// 是 DoH，tcp:// 是 DoT，"
                       "也可直接写 1.1.1.1 这类明文地址。留空则不改动系统 DNS。"),
        dnsGroup);
    dnsHint->setObjectName(QStringLiteral("hint"));
    dnsHint->setWordWrap(true);
    dnsLayout->addWidget(dnsHint);
    layout->addWidget(dnsGroup);

    // ---- 其它 ----
    auto *miscGroup = new QGroupBox(QStringLiteral("其它"), content);
    auto *miscLayout = new QVBoxLayout(miscGroup);
    miscLayout->setSpacing(8);
    m_autoStart = new QCheckBox(QStringLiteral("随客户端启动自动开启代理"), miscGroup);
    m_appProxy = new QCheckBox(QStringLiteral("客户端自身请求也走本地代理"), miscGroup);
    m_subViaProxy = new QCheckBox(QStringLiteral("更新订阅时走本地代理"), miscGroup);
    miscLayout->addWidget(m_autoStart);
    miscLayout->addWidget(m_appProxy);
    miscLayout->addWidget(m_subViaProxy);

    auto *controlRow = new QHBoxLayout();
    m_toggleButton = new QPushButton(QStringLiteral("启动代理"), miscGroup);
    m_toggleButton->setObjectName(QStringLiteral("primary"));
    auto *restartBtn = new QPushButton(QStringLiteral("重启内核"), miscGroup);
    auto *openDirBtn = new QPushButton(QStringLiteral("打开配置目录"), miscGroup);
    controlRow->addWidget(m_toggleButton);
    controlRow->addWidget(restartBtn);
    controlRow->addWidget(openDirBtn);
    controlRow->addStretch(1);
    miscLayout->addLayout(controlRow);
    layout->addWidget(miscGroup);
    layout->addStretch(1);

    connect(m_mixedMode, &QCheckBox::toggled, this, [this](bool) { updatePortHint(); });
    connect(m_mixedPort, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) { updatePortHint(); });
    connect(m_httpPort, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int) { updatePortHint(); });
    connect(resetBypass, &QPushButton::clicked, this, [this]() {
        m_bypassList->setText(SystemProxy::defaultBypassList());
    });
    connect(m_routingMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                m_customDirect->setEnabled(m_routingMode->currentData().toString()
                                           == QStringLiteral("custom"));
            });
    connect(m_dnsEnabled, &QCheckBox::toggled, this, [this](bool on) {
        m_dnsDomestic->setEnabled(on);
        m_dnsForeign->setEnabled(on);
        m_dnsStrategy->setEnabled(on);
        m_dnsViaProxy->setEnabled(on);
    });
    connect(m_toggleButton, &QPushButton::clicked, this, &ProxySettingsDialog::toggleCore);
    connect(restartBtn, &QPushButton::clicked, this, &ProxySettingsDialog::restartCore);
    connect(openDirBtn, &QPushButton::clicked, this, &ProxySettingsDialog::openConfigDir);

    return page;
}

// -------------------------------------------------------------------- 日志页

QWidget *ProxySettingsDialog::buildLogTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(10);

    m_logStatus = new QLabel(page);
    m_logStatus->setObjectName(QStringLiteral("title"));
    m_logStatus->setWordWrap(true);
    layout->addWidget(m_logStatus);

    m_coreInfo = new QLabel(page);
    m_coreInfo->setObjectName(QStringLiteral("hint"));
    m_coreInfo->setWordWrap(true);
    m_coreInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_coreInfo);

    m_logView = new QPlainTextEdit(page);
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(3000);
    m_logView->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont mono = m_logView->font();
    mono.setFamily(QStringLiteral("Consolas"));
    mono.setPointSize(9);
    m_logView->setFont(mono);
    layout->addWidget(m_logView, 1);

    auto *row = new QHBoxLayout();
    auto *clearBtn = new QPushButton(QStringLiteral("清空"), page);
    auto *copyBtn = new QPushButton(QStringLiteral("复制全部"), page);
    auto *reloadBtn = new QPushButton(QStringLiteral("刷新内核信息"), page);
    auto *openDirBtn = new QPushButton(QStringLiteral("打开配置目录"), page);
    row->addWidget(clearBtn);
    row->addWidget(copyBtn);
    row->addWidget(reloadBtn);
    row->addWidget(openDirBtn);
    row->addStretch(1);
    layout->addLayout(row);

    connect(clearBtn, &QPushButton::clicked, this, [this]() { m_logView->clear(); });
    connect(copyBtn, &QPushButton::clicked, this, [this]() {
        if (QClipboard *clipboard = QGuiApplication::clipboard()) {
            clipboard->setText(m_logView->toPlainText());
        }
    });
    connect(reloadBtn, &QPushButton::clicked, this, &ProxySettingsDialog::refreshCoreInfo);
    connect(openDirBtn, &QPushButton::clicked, this, &ProxySettingsDialog::openConfigDir);

    return page;
}

QWidget *ProxySettingsDialog::buildBottomBar()
{
    auto *bar = new QWidget(this);
    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    m_stateLabel = new QLabel(bar);
    m_stateLabel->setObjectName(QStringLiteral("hint"));
    layout->addWidget(m_stateLabel, 1);

    auto *saveBtn = new QPushButton(QStringLiteral("保存并应用"), bar);
    saveBtn->setObjectName(QStringLiteral("primary"));
    auto *closeBtn = new QPushButton(QStringLiteral("关闭"), bar);
    layout->addWidget(saveBtn);
    layout->addWidget(closeBtn);

    connect(saveBtn, &QPushButton::clicked, this, [this]() {
        saveUiToSettings(true);
        refreshCoreInfo();
        updateStatus();
        m_tabs->setCurrentIndex(3);
        appendNote(QStringLiteral("设置已保存"));
    });
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
    return bar;
}

// ------------------------------------------------------------------- 数据刷新

void ProxySettingsDialog::refreshServerTable(const QString &selectId)
{
    if (!m_serverTable || !m_service) {
        return;
    }
    ProxyStore *store = m_service->store();
    const QString keep = selectId.isEmpty() ? selectedNodeId() : selectId;
    const QList<ProxyNode> nodes = store->nodes();
    const QString activeId = store->settings().activeNodeId;

    m_serverTable->blockSignals(true);
    m_serverTable->clearContents();
    m_serverTable->setRowCount(nodes.size());

    int keepRow = -1;
    for (int i = 0; i < nodes.size(); ++i) {
        const ProxyNode &node = nodes[i];
        const bool active = node.id == activeId;

        auto *nameItem = new QTableWidgetItem(active ? QStringLiteral("● ") + node.name
                                                     : node.name);
        nameItem->setData(Qt::UserRole, node.id);
        nameItem->setToolTip(node.sourceUrl.isEmpty() ? node.endpoint() : node.sourceUrl);
        if (active) {
            nameItem->setForeground(QColor(QStringLiteral("#2dd4bf")));
            QFont font = nameItem->font();
            font.setBold(true);
            nameItem->setFont(font);
        }
        m_serverTable->setItem(i, 0, nameItem);

        auto *protocolItem = new QTableWidgetItem(node.protocolLabel());
        m_serverTable->setItem(i, 1, protocolItem);

        m_serverTable->setItem(i, 2, new QTableWidgetItem(networkLabel(node)));
        m_serverTable->setItem(i, 3, new QTableWidgetItem(securityLabel(node)));

        auto *endpointItem = new QTableWidgetItem(node.endpoint());
        m_serverTable->setItem(i, 4, endpointItem);

        auto *latencyItem = new QTableWidgetItem(formatLatency(node.latencyMs));
        latencyItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        if (node.latencyMs >= 0) {
            latencyItem->setForeground(QColor(node.latencyMs < 200
                                                  ? QStringLiteral("#34d399")
                                                  : (node.latencyMs < 600
                                                         ? QStringLiteral("#fbbf24")
                                                         : QStringLiteral("#f87171"))));
        }
        m_serverTable->setItem(i, 5, latencyItem);

        auto *sourceItem = new QTableWidgetItem(sourceLabel(store, node));
        sourceItem->setForeground(QColor(QStringLiteral("#7f8ea3")));
        m_serverTable->setItem(i, 6, sourceItem);

        if (node.id == keep) {
            keepRow = i;
        }
    }

    if (keepRow < 0 && !nodes.isEmpty()) {
        keepRow = 0;
        for (int i = 0; i < nodes.size(); ++i) {
            if (nodes[i].id == activeId) {
                keepRow = i;
                break;
            }
        }
    }
    if (keepRow >= 0) {
        m_serverTable->setCurrentCell(keepRow, 0);
    }
    m_serverTable->blockSignals(false);

    const ProxyNode active = store->activeNode();
    m_serverSummary->setText(
        QStringLiteral("共 %1 个节点%2")
            .arg(nodes.size())
            .arg(active.isValid()
                     ? QStringLiteral("　当前：%1（%2）").arg(active.name, active.endpoint())
                     : QStringLiteral("　当前未选择节点")));
}

void ProxySettingsDialog::refreshSubscriptionTable(const QString &selectId)
{
    if (!m_subscriptionTable || !m_service) {
        return;
    }
    ProxyStore *store = m_service->store();
    const QString keep = selectId.isEmpty() ? selectedSubscriptionId() : selectId;
    const QList<ProxySubscription> subscriptions = store->subscriptions();

    m_subscriptionTable->blockSignals(true);
    m_subscriptionTable->clearContents();
    m_subscriptionTable->setRowCount(subscriptions.size());

    int keepRow = -1;
    for (int i = 0; i < subscriptions.size(); ++i) {
        const ProxySubscription &subscription = subscriptions[i];

        auto *nameItem = new QTableWidgetItem(subscription.name.isEmpty()
                                                  ? QStringLiteral("未命名订阅")
                                                  : subscription.name);
        nameItem->setData(Qt::UserRole, subscription.id);
        nameItem->setToolTip(subscription.url);
        m_subscriptionTable->setItem(i, 0, nameItem);

        const int count = store->nodeCountForSubscription(subscription.id);
        auto *countItem = new QTableWidgetItem(QString::number(count));
        countItem->setTextAlignment(Qt::AlignCenter);
        m_subscriptionTable->setItem(i, 1, countItem);

        auto *timeItem = new QTableWidgetItem(formatTime(subscription.lastUpdate));
        m_subscriptionTable->setItem(i, 2, timeItem);

        QString traffic = QStringLiteral("—");
        if (subscription.total > 0) {
            traffic = QStringLiteral("%1 / %2")
                          .arg(formatBytes(subscription.upload + subscription.download),
                               formatBytes(subscription.total));
        }
        auto *trafficItem = new QTableWidgetItem(traffic);
        const QString expire = formatExpire(subscription.expire);
        if (!expire.isEmpty()) {
            trafficItem->setToolTip(QStringLiteral("到期：%1").arg(expire));
        }
        m_subscriptionTable->setItem(i, 3, trafficItem);

        QString status = subscription.lastStatus;
        if (status.size() > 60) {
            status = status.left(60) + QStringLiteral("…");
        }
        if (!subscription.enabled) {
            status = QStringLiteral("（已停用）") + status;
        }
        auto *statusItem = new QTableWidgetItem(status);
        statusItem->setToolTip(subscription.lastStatus);
        m_subscriptionTable->setItem(i, 4, statusItem);

        if (subscription.id == keep) {
            keepRow = i;
        }
    }
    if (keepRow < 0 && !subscriptions.isEmpty()) {
        keepRow = 0;
    }
    if (keepRow >= 0) {
        m_subscriptionTable->setCurrentCell(keepRow, 0);
    }
    m_subscriptionTable->blockSignals(false);

    m_subscriptionSummary->setText(
        subscriptions.isEmpty()
            ? QStringLiteral("还没有订阅。添加机场订阅地址后，程序会按间隔自动拉取节点。")
            : QStringLiteral("共 %1 条订阅，%2 个节点来自订阅")
                  .arg(subscriptions.size())
                  .arg([&]() {
                      int total = 0;
                      for (const ProxySubscription &subscription : subscriptions) {
                          total += store->nodeCountForSubscription(subscription.id);
                      }
                      return total;
                  }()));
}

void ProxySettingsDialog::loadSettingsToUi()
{
    if (!m_service) {
        return;
    }
    const ProxySettings settings = m_service->store()->settings();

    m_mixedMode->setChecked(settings.mixedMode);
    m_mixedPort->setValue(settings.mixedPort);
    m_socksPort->setValue(settings.socksPort);
    m_httpPort->setValue(settings.httpPort);
    m_allowLan->setChecked(settings.allowLan);
    m_udp->setChecked(settings.udp);

    m_enableSystemProxy->setChecked(settings.enableSystemProxy);
    m_bypassList->setText(settings.bypassList);
    m_restoreOnExit->setChecked(settings.restoreOnExit);

    const int routingIndex = m_routingMode->findData(settings.routingMode);
    m_routingMode->setCurrentIndex(routingIndex >= 0 ? routingIndex : 1);
    m_customDirect->setPlainText(settings.customDirect);
    m_customDirect->setEnabled(settings.routingMode == QStringLiteral("custom"));

    m_dnsEnabled->setChecked(settings.dnsEnabled);
    m_dnsDomestic->setText(settings.dnsDomestic);
    m_dnsForeign->setText(settings.dnsForeign);
    const int strategyIndex = m_dnsStrategy->findData(settings.dnsQueryStrategy);
    m_dnsStrategy->setCurrentIndex(strategyIndex >= 0 ? strategyIndex : 0);
    m_dnsViaProxy->setChecked(settings.dnsViaProxy);
    m_dnsDomestic->setEnabled(settings.dnsEnabled);
    m_dnsForeign->setEnabled(settings.dnsEnabled);
    m_dnsStrategy->setEnabled(settings.dnsEnabled);
    m_dnsViaProxy->setEnabled(settings.dnsEnabled);

    m_autoStart->setChecked(settings.autoStart);
    m_appProxy->setChecked(settings.appProxy);
    m_subViaProxy->setChecked(settings.subscriptionViaProxy);
    m_autoUpdateSubs->setChecked(settings.autoUpdateSubscriptions);

    updatePortHint();
}

void ProxySettingsDialog::updatePortHint()
{
    if (!m_mixedMode || !m_portHint) {
        return;
    }
    const bool mixed = m_mixedMode->isChecked();
    m_mixedPort->setEnabled(mixed);
    m_socksPort->setEnabled(!mixed);
    m_httpPort->setEnabled(!mixed);
    m_portHint->setText(QStringLiteral("系统代理与浏览器将连接到 127.0.0.1:%1（%2）")
                            .arg(QString::number(mixed ? m_mixedPort->value()
                                                       : m_httpPort->value()),
                                 mixed ? QStringLiteral("HTTP + SOCKS 混合")
                                       : QStringLiteral("HTTP 独立端口")));
}

void ProxySettingsDialog::saveUiToSettings(bool apply)
{
    if (!m_service) {
        return;
    }
    ProxyStore *store = m_service->store();
    ProxySettings settings = store->settings();

    settings.mixedMode = m_mixedMode->isChecked();
    settings.mixedPort = m_mixedPort->value();
    settings.socksPort = m_socksPort->value();
    settings.httpPort = m_httpPort->value();
    settings.allowLan = m_allowLan->isChecked();
    settings.udp = m_udp->isChecked();

    settings.enableSystemProxy = m_enableSystemProxy->isChecked();
    settings.bypassList = m_bypassList->text().trimmed();
    settings.restoreOnExit = m_restoreOnExit->isChecked();

    settings.routingMode = m_routingMode->currentData().toString();
    settings.customDirect = m_customDirect->toPlainText();

    settings.dnsEnabled = m_dnsEnabled->isChecked();
    settings.dnsDomestic = m_dnsDomestic->text().trimmed();
    settings.dnsForeign = m_dnsForeign->text().trimmed();
    settings.dnsQueryStrategy = m_dnsStrategy->currentData().toString();
    settings.dnsViaProxy = m_dnsViaProxy->isChecked();

    settings.autoStart = m_autoStart->isChecked();
    settings.appProxy = m_appProxy->isChecked();
    settings.subscriptionViaProxy = m_subViaProxy->isChecked();
    settings.autoUpdateSubscriptions = m_autoUpdateSubs->isChecked();

    store->setSettings(settings);
    if (apply) {
        m_service->applySettings();
    }
}

void ProxySettingsDialog::updateStatus()
{
    if (!m_service || !m_stateLabel) {
        return;
    }
    const bool running = m_service->isRunning();
    const bool systemProxy = m_service->systemProxyActive();
    const ProxyNode active = m_service->store()->activeNode();

    QString text = QStringLiteral("内核：%1　系统代理：%2")
                       .arg(running ? QStringLiteral("运行中") : QStringLiteral("已停止"),
                            systemProxy ? QStringLiteral("已开启")
                                        : QStringLiteral("未开启"));
    if (active.isValid()) {
        text += QStringLiteral("　当前：%1").arg(active.name);
    } else {
        text += QStringLiteral("　当前：未选择节点");
    }
    m_stateLabel->setText(text);
    if (m_logStatus) {
        m_logStatus->setText(QStringLiteral("实时日志 · %1").arg(text));
    }
    if (m_toggleButton) {
        m_toggleButton->setText(running ? QStringLiteral("停止代理")
                                        : QStringLiteral("启动代理"));
    }
}

void ProxySettingsDialog::appendLog(const QString &line)
{
    if (!m_logView || line.isEmpty()) {
        return;
    }
    m_logView->appendPlainText(line);
    // 始终保持滚动条在底部，日志才像「实时」的。
    if (QScrollBar *bar = m_logView->verticalScrollBar()) {
        bar->setValue(bar->maximum());
    }
}

void ProxySettingsDialog::appendNote(const QString &text)
{
    appendLog(QStringLiteral("[%1] %2")
                  .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), text));
}

void ProxySettingsDialog::refreshCoreInfo()
{
    if (!m_coreInfo || !m_service) {
        return;
    }
    const QString corePath = XrayCore::resolveCorePath();
    if (corePath.isEmpty()) {
        m_coreInfo->setText(
            QStringLiteral("未找到 Xray 内核（应为 xray/%1/xray.exe），"
                           "请重新安装客户端。")
                .arg(XrayCore::targetArchitecture()));
        return;
    }
    const QString version = m_service->coreVersion();
    m_coreInfo->setText(QStringLiteral("内核：%1（%2）\n路径：%3\n配置：%4")
                            .arg(version.isEmpty() ? QStringLiteral("Xray") : version,
                                 XrayCore::targetArchitecture(), corePath,
                                 XrayCore::dataDir() + QStringLiteral("/config.json")));
}

// --------------------------------------------------------------------- 槽实现

QString ProxySettingsDialog::selectedNodeId() const
{
    if (!m_serverTable) {
        return QString();
    }
    const int row = m_serverTable->currentRow();
    if (row < 0) {
        return QString();
    }
    const QTableWidgetItem *item = m_serverTable->item(row, 0);
    return item ? item->data(Qt::UserRole).toString() : QString();
}

QString ProxySettingsDialog::selectedSubscriptionId() const
{
    if (!m_subscriptionTable) {
        return QString();
    }
    const int row = m_subscriptionTable->currentRow();
    if (row < 0) {
        return QString();
    }
    const QTableWidgetItem *item = m_subscriptionTable->item(row, 0);
    return item ? item->data(Qt::UserRole).toString() : QString();
}

void ProxySettingsDialog::addServer()
{
    if (!m_service) {
        return;
    }
    ProxyNodeDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const ProxyNode node = dialog.node();
    m_service->store()->upsertNode(node);
    refreshServerTable(node.id);
}

void ProxySettingsDialog::editServer()
{
    if (!m_service) {
        return;
    }
    const QString id = selectedNodeId();
    if (id.isEmpty()) {
        return;
    }
    const ProxyNode node = m_service->store()->nodeById(id);
    if (!node.isValid()) {
        return;
    }
    ProxyNodeDialog dialog(this);
    dialog.setNode(node);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    m_service->store()->upsertNode(dialog.node());
    refreshServerTable(id);
    if (m_service->isRunning() && m_service->store()->settings().activeNodeId == id) {
        m_service->applySettings();
    }
}

void ProxySettingsDialog::removeServer()
{
    if (!m_service) {
        return;
    }
    const QString id = selectedNodeId();
    if (id.isEmpty()) {
        return;
    }
    const ProxyNode node = m_service->store()->nodeById(id);
    const auto answer = QMessageBox::question(
        this, QStringLiteral("删除节点"),
        QStringLiteral("确定删除「%1」吗？").arg(node.name));
    if (answer != QMessageBox::Yes) {
        return;
    }
    m_service->store()->removeNode(id);
    refreshServerTable();
    if (m_service->isRunning()) {
        m_service->applySettings();
    }
}

void ProxySettingsDialog::setCurrentServer()
{
    if (!m_service) {
        return;
    }
    const QString id = selectedNodeId();
    if (id.isEmpty()) {
        return;
    }
    QString error;
    if (!m_service->setActiveNode(id, &error)) {
        QMessageBox::warning(this, QStringLiteral("切换失败"), error);
        return;
    }
    refreshServerTable(id);
    updateStatus();
}

void ProxySettingsDialog::importLinks()
{
    if (!m_service) {
        return;
    }
    bool ok = false;
    const QString text = QInputDialog::getMultiLineText(
        this, QStringLiteral("导入分享链接"),
        QStringLiteral("每行一条，支持 vmess:// vless:// trojan:// ss:// socks:// http://"),
        QString(), &ok);
    if (!ok || text.trimmed().isEmpty()) {
        return;
    }
    const ProxyParseResult result = parseProxyLinks(text);
    for (const ProxyNode &node : result.nodes) {
        m_service->store()->upsertNode(node);
    }
    refreshServerTable(result.nodes.isEmpty() ? QString() : result.nodes.first().id);
    QString message = QStringLiteral("已导入 %1 个节点").arg(result.nodes.size());
    if (!result.errors.isEmpty()) {
        message += QStringLiteral("\n以下 %1 条未能识别：\n%2")
                       .arg(result.errors.size())
                       .arg(result.errors.mid(0, 8).join(QLatin1Char('\n')));
    }
    QMessageBox::information(this, QStringLiteral("导入完成"), message);
}

void ProxySettingsDialog::importFile()
{
    if (!m_service) {
        return;
    }
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("导入节点文件"), QDir::homePath(),
        QStringLiteral("节点/订阅文件 (*.txt *.json *.conf *.yaml *.yml);;所有文件 (*)"));
    if (path.isEmpty()) {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, QStringLiteral("读取失败"), file.errorString());
        return;
    }
    const QByteArray payload = file.readAll();
    file.close();

    ProxyParseResult result = parseSubscriptionPayload(payload);
    if (!result.ok()) {
        result = parseProxyLinks(QString::fromUtf8(payload));
    }
    for (const ProxyNode &node : result.nodes) {
        m_service->store()->upsertNode(node);
    }
    refreshServerTable(result.nodes.isEmpty() ? QString() : result.nodes.first().id);
    if (result.nodes.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("导入失败"),
                             result.errorSummary().isEmpty()
                                 ? QStringLiteral("文件里没有可识别的节点")
                                 : result.errorSummary());
        return;
    }
    QMessageBox::information(
        this, QStringLiteral("导入完成"),
        QStringLiteral("已从文件导入 %1 个节点").arg(result.nodes.size()));
}

void ProxySettingsDialog::importClipboard()
{
    if (!m_service) {
        return;
    }
    QClipboard *clipboard = QGuiApplication::clipboard();
    if (!clipboard) {
        return;
    }
    const QString text = clipboard->text();
    if (text.trimmed().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("剪贴板为空"),
                                 QStringLiteral("先把分享链接复制到剪贴板。"));
        return;
    }
    ProxyParseResult result = parseProxyLinks(text);
    if (!result.ok()) {
        result = parseSubscriptionPayload(text.toUtf8());
    }
    for (const ProxyNode &node : result.nodes) {
        m_service->store()->upsertNode(node);
    }
    refreshServerTable(result.nodes.isEmpty() ? QString() : result.nodes.first().id);
    if (result.nodes.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("没有识别到节点"),
                             result.errorSummary().isEmpty()
                                 ? QStringLiteral("剪贴板里没有可用的分享链接")
                                 : result.errorSummary());
        return;
    }
    QMessageBox::information(
        this, QStringLiteral("导入完成"),
        QStringLiteral("已从剪贴板导入 %1 个节点").arg(result.nodes.size()));
}

void ProxySettingsDialog::exportLinks()
{
    if (!m_service) {
        return;
    }
    const QList<ProxyNode> nodes = m_service->store()->nodes();
    if (nodes.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("没有节点"),
                                 QStringLiteral("当前没有可导出的节点。"));
        return;
    }
    QStringList links;
    for (const ProxyNode &node : nodes) {
        links << nodeToLink(node);
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出节点"),
        QDir::homePath() + QStringLiteral("/jsspace-nodes.txt"),
        QStringLiteral("文本文件 (*.txt);;所有文件 (*)"));
    if (path.isEmpty()) {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("写入失败"), file.errorString());
        return;
    }
    file.write(links.join(QLatin1Char('\n')).toUtf8());
    file.close();
    QMessageBox::information(this, QStringLiteral("导出完成"),
                             QStringLiteral("已导出 %1 条链接到：\n%2").arg(links.size()).arg(path));
}

void ProxySettingsDialog::updateLatencyCell(const QString &nodeId, qint64 milliseconds)
{
    if (!m_serverTable || nodeId.isEmpty()) {
        return;
    }
    for (int row = 0; row < m_serverTable->rowCount(); ++row) {
        const QTableWidgetItem *nameItem = m_serverTable->item(row, 0);
        if (!nameItem || nameItem->data(Qt::UserRole).toString() != nodeId) {
            continue;
        }
        QTableWidgetItem *latencyItem = m_serverTable->item(row, 5);
        if (!latencyItem) {
            latencyItem = new QTableWidgetItem;
            m_serverTable->setItem(row, 5, latencyItem);
        }
        latencyItem->setText(formatLatency(milliseconds));
        latencyItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        latencyItem->setForeground(QColor(milliseconds < 0
                                              ? QStringLiteral("#5b6b82")
                                              : (milliseconds < 200
                                                     ? QStringLiteral("#34d399")
                                                     : (milliseconds < 600
                                                            ? QStringLiteral("#fbbf24")
                                                            : QStringLiteral("#f87171")))));
        if (m_latencyTotal > 0) {
            ++m_latencyDone;
            if (m_serverSummary) {
                m_serverSummary->setText(
                    QStringLiteral("测速中 %1/%2 …（结果会逐个填入延迟列）")
                        .arg(qMin(m_latencyDone, m_latencyTotal))
                        .arg(m_latencyTotal));
            }
        }
        return;
    }
}

void ProxySettingsDialog::updateLatencyButtons()
{
    const bool busy = m_service && m_service->latencyBusy();
    if (m_testButton) {
        m_testButton->setEnabled(!busy);
    }
    if (m_testAllButton) {
        m_testAllButton->setEnabled(!busy);
    }
}

void ProxySettingsDialog::testSelected()
{
    if (!m_service) {
        return;
    }
    const QString id = selectedNodeId();
    if (id.isEmpty()) {
        appendNote(QStringLiteral("请先选中一个节点再测速"));
        return;
    }
    m_latencyTotal = 1;
    m_latencyDone = 0;
    m_service->testLatency(id);
    updateLatencyButtons();
    appendNote(QStringLiteral("正在测速…"));
}

void ProxySettingsDialog::testAll()
{
    if (!m_service) {
        return;
    }
    const int count = static_cast<int>(m_service->store()->nodes().size());
    if (count == 0) {
        appendNote(QStringLiteral("还没有节点可以测速"));
        return;
    }
    m_latencyTotal = count;
    m_latencyDone = 0;
    m_service->testLatencyAll();
    updateLatencyButtons();
    appendNote(QStringLiteral("正在测速 %1 个节点（并发 %2）…").arg(count).arg(8));
}

void ProxySettingsDialog::addSubscription()
{
    if (!m_service) {
        return;
    }
    SubscriptionEditor editor(ProxySubscription(), this);
    if (editor.exec() != QDialog::Accepted) {
        return;
    }
    const ProxySubscription subscription = editor.result();
    m_service->store()->upsertSubscription(subscription);
    refreshSubscriptionTable(subscription.id);
    saveUiToSettings(false);
    m_service->updateSubscription(subscription.id);
    appendNote(QStringLiteral("正在拉取订阅…"));
}

void ProxySettingsDialog::editSubscription()
{
    if (!m_service) {
        return;
    }
    const QString id = selectedSubscriptionId();
    if (id.isEmpty()) {
        return;
    }
    ProxySubscription subscription = m_service->store()->subscriptionById(id);
    if (subscription.id.isEmpty()) {
        return;
    }
    const QString oldUrl = subscription.url;
    SubscriptionEditor editor(subscription, this);
    if (editor.exec() != QDialog::Accepted) {
        return;
    }
    subscription = editor.result();
    m_service->store()->upsertSubscription(subscription);
    refreshSubscriptionTable(subscription.id);
    if (subscription.url != oldUrl) {
        m_service->updateSubscription(subscription.id);
    }
}

void ProxySettingsDialog::removeSubscription()
{
    if (!m_service) {
        return;
    }
    const QString id = selectedSubscriptionId();
    if (id.isEmpty()) {
        return;
    }
    const ProxySubscription subscription = m_service->store()->subscriptionById(id);
    const auto answer = QMessageBox::question(
        this, QStringLiteral("删除订阅"),
        QStringLiteral("确定删除「%1」以及它带来的 %2 个节点吗？")
            .arg(subscription.name)
            .arg(m_service->store()->nodeCountForSubscription(id)));
    if (answer != QMessageBox::Yes) {
        return;
    }
    m_service->store()->removeSubscription(id);
    refreshSubscriptionTable();
    refreshServerTable();
    if (m_service->isRunning()) {
        m_service->applySettings();
    }
}

void ProxySettingsDialog::updateSelectedSubscription()
{
    if (!m_service) {
        return;
    }
    const QString id = selectedSubscriptionId();
    if (id.isEmpty()) {
        return;
    }
    m_service->updateSubscription(id);
    appendNote(QStringLiteral("正在更新订阅…"));
}

void ProxySettingsDialog::toggleCore()
{
    if (!m_service) {
        return;
    }
    if (m_service->isRunning()) {
        m_service->stop();
    } else {
        saveUiToSettings(false);
        QString error;
        if (!m_service->start(&error)) {
            QMessageBox::warning(this, QStringLiteral("启动失败"), error);
        }
    }
    updateStatus();
}

void ProxySettingsDialog::restartCore()
{
    if (!m_service) {
        return;
    }
    saveUiToSettings(false);
    QString error;
    if (!m_service->restart(&error)) {
        QMessageBox::warning(this, QStringLiteral("重启失败"), error);
    }
    updateStatus();
}

void ProxySettingsDialog::openConfigDir()
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(XrayCore::dataDir()));
}

void ProxySettingsDialog::closeEvent(QCloseEvent *event)
{
    QDialog::closeEvent(event);
}
