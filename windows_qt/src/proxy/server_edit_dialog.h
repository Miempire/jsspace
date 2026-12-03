#pragma once

#include <QDialog>
#include <QList>

#include "proxy_node.h"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLineEdit;
class QSpinBox;

/// 节点编辑器：手动填写或粘贴分享链接后修改。
///
/// 不同协议用到的字段差别很大（VMess 要 UUID、Shadowsocks 要加密方法…），
/// 所以表单一次性建好，再按协议/传输/安全类型动态显示相应行。
class ProxyNodeDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ProxyNodeDialog(QWidget *parent = nullptr);

    void setNode(const ProxyNode &node);
    ProxyNode node() const;

private:
    void buildUi();
    void updateVisibility();
    void fillFromLink();
    void accept() override;

    /// 同时隐藏/显示某一行（字段 + 左侧标签）。
    void showRow(QWidget *field, bool visible);
    void applyNodeToUi(const ProxyNode &node);
    void applyVisibilityForProtocol();

    QFormLayout *m_form = nullptr;
    QLineEdit *m_name = nullptr;
    QComboBox *m_protocol = nullptr;
    QLineEdit *m_address = nullptr;
    QSpinBox *m_port = nullptr;
    QLineEdit *m_uuid = nullptr;
    QSpinBox *m_alterId = nullptr;
    QComboBox *m_cipher = nullptr;
    QComboBox *m_flow = nullptr;
    QLineEdit *m_password = nullptr;
    QComboBox *m_method = nullptr;
    QLineEdit *m_username = nullptr;
    QComboBox *m_network = nullptr;
    QComboBox *m_headerType = nullptr;
    QLineEdit *m_host = nullptr;
    QLineEdit *m_path = nullptr;
    QLineEdit *m_serviceName = nullptr;
    QComboBox *m_transportMode = nullptr;
    QComboBox *m_securityType = nullptr;
    QLineEdit *m_sni = nullptr;
    QLineEdit *m_alpn = nullptr;
    QComboBox *m_fingerprint = nullptr;
    QLineEdit *m_publicKey = nullptr;
    QLineEdit *m_shortId = nullptr;
    QLineEdit *m_spiderX = nullptr;
    QCheckBox *m_udp = nullptr;

    QString m_id;
    QString m_sourceUrl;
};
