#pragma once

#include <QDialog>
#include <QPoint>
#include <QString>

#include "proxy_node.h"
#include "xray_log.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTabWidget;
class ProxyService;

/// 托盘菜单「代理设置」打开的设置窗口。
///
/// 四页：
///  1. 服务器：节点列表、导入导出、测速、切换当前节点；
///  2. 订阅：订阅地址管理、拉取与流量信息；
///  3. 代理：本地端口、分流、Windows 系统代理、启动行为；
///  4. 日志：内核输出，方便排查连不上的问题。
class ProxySettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ProxySettingsDialog(ProxyService *service, QWidget *parent = nullptr);

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    QWidget *buildServerTab();
    QWidget *buildSubscriptionTab();
    QWidget *buildProxyTab();
    QWidget *buildConnectionTab();
    QWidget *buildLogTab();
    QWidget *buildBottomBar();

    void refreshServerTable(const QString &selectId = QString());
    void refreshSubscriptionTable(const QString &selectId = QString());
    /// 只刷新某一行的延迟单元格，测速时不再整表重建。
    void updateLatencyCell(const QString &nodeId, qint64 milliseconds);
    void updateLatencyButtons();
    /// 服务器列表的搜索过滤与按钮可用状态。
    bool serverRowMatches(const ProxyNode &node) const;
    void refreshServerButtons();
    void showServerContextMenu(const QPoint &pos);

    // ---- 连接页 ----
    void appendAccessEvent(const XrayAccessEvent &event);
    void applyConnectionFilter();
    void clearConnectionTable();
    bool connectionRowVisible(int row) const;
    void updateConnectionSummary();

    // ---- 内核更新 ----
    void checkCoreUpdate();
    void installCoreUpdate();
    void onCoreUpdateChecked(bool hasUpdate, const QString &current, const QString &latest,
                             const QString &assetName);
    void loadSettingsToUi();
    void saveUiToSettings(bool apply);
    void updatePortHint();
    void updateStatus();
    void appendLog(const QString &line);
    /// 界面自己的提示行，带时间戳后追加到日志窗口。
    void appendNote(const QString &text);
    void refreshCoreInfo();

    // 服务器页
    void addServer();
    void editServer();
    void removeServer();
    void setCurrentServer();
    void importLinks();
    void importFile();
    void importClipboard();
    void exportLinks();
    void testSelected();
    void testAll();

    // 订阅页
    void addSubscription();
    void editSubscription();
    void removeSubscription();
    void updateSelectedSubscription();

    // 其它
    void toggleCore();
    void restartCore();
    void openConfigDir();

    QString selectedNodeId() const;
    QString selectedSubscriptionId() const;

    ProxyService *m_service = nullptr;
    QTabWidget *m_tabs = nullptr;

    // 服务器页
    QTableWidget *m_serverTable = nullptr;
    QLabel *m_serverSummary = nullptr;
    QLineEdit *m_serverFilter = nullptr;
    QPushButton *m_testButton = nullptr;
    QPushButton *m_testAllButton = nullptr;
    QPushButton *m_editButton = nullptr;
    QPushButton *m_removeButton = nullptr;
    QPushButton *m_currentButton = nullptr;
    /// 本轮测速的进度，用于在汇总行显示「测速中 3/20」。
    int m_latencyTotal = 0;
    int m_latencyDone = 0;

    // 连接页
    QTableWidget *m_connTable = nullptr;
    QComboBox *m_connFilter = nullptr;
    QLineEdit *m_connSearch = nullptr;
    QLabel *m_connSummary = nullptr;

    // 订阅页
    QTableWidget *m_subscriptionTable = nullptr;
    QCheckBox *m_autoUpdateSubs = nullptr;
    QLabel *m_subscriptionSummary = nullptr;

    // 设置页
    QCheckBox *m_mixedMode = nullptr;
    QSpinBox *m_mixedPort = nullptr;
    QSpinBox *m_socksPort = nullptr;
    QSpinBox *m_httpPort = nullptr;
    QCheckBox *m_allowLan = nullptr;
    QCheckBox *m_udp = nullptr;
    QCheckBox *m_enableSystemProxy = nullptr;
    QLineEdit *m_bypassList = nullptr;
    QCheckBox *m_restoreOnExit = nullptr;
    QComboBox *m_routingMode = nullptr;
    QPlainTextEdit *m_customDirect = nullptr;
    QCheckBox *m_bypassSite = nullptr;
    QCheckBox *m_dnsEnabled = nullptr;
    QLineEdit *m_dnsDomestic = nullptr;
    QLineEdit *m_dnsForeign = nullptr;
    QComboBox *m_dnsStrategy = nullptr;
    QCheckBox *m_dnsViaProxy = nullptr;
    QCheckBox *m_autoStart = nullptr;
    QCheckBox *m_appProxy = nullptr;
    QCheckBox *m_subViaProxy = nullptr;
    QLabel *m_portHint = nullptr;
    QPushButton *m_toggleButton = nullptr;

    // 日志页
    QPlainTextEdit *m_logView = nullptr;
    QLabel *m_coreInfo = nullptr;
    QLabel *m_logStatus = nullptr;
    QLabel *m_coreVersion = nullptr;
    QLabel *m_updateStatus = nullptr;
    QPushButton *m_checkUpdateButton = nullptr;
    QPushButton *m_installUpdateButton = nullptr;
    QProgressBar *m_updateProgress = nullptr;
    bool m_updateAvailable = false;

    // 底部状态
    QLabel *m_stateLabel = nullptr;
    QLabel *m_saveHint = nullptr;
};
