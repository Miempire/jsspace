#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>

class QNetworkAccessManager;

/// JSL 私有协议隧道的生命周期管理。
///
/// 三处 hook（见同目录 JSL_INTEGRATION.md）：
///  1) 设置面板保存时：  tunnel->configure(enabled, server, psk);
///  2) 起 Xray 之前：    if (!tunnel->start()) return;
///  3) 生成 Xray 配置时：outbound 的 address/port 用 tunnel->localHost()/tcpPort()
///
/// 只负责把 jsl.exe 起来/停掉，不碰 Xray 配置本身。
class JslTunnel : public QObject
{
    Q_OBJECT

public:
    explicit JslTunnel(QObject *parent = nullptr);
    ~JslTunnel() override;

    /// 全局单例：xray_core.cpp 生成配置时直接取用
    static JslTunnel &instance();

    bool isEnabled() const { return m_enabled; }
    bool isRunning() const { return m_running; }

    QString serverAddr() const { return m_server; }
    QString psk() const { return m_psk; }

    /// 客户端内部用的本地 CONNECT 代理端口（只给自家服务流量走）
    int proxyPort() const { return 15620; }

    /// 写入内存并持久化到 QSettings（jsl/enabled, jsl/server, jsl/psk）
    void configure(bool enabled, const QString &server, const QString &psk);

    /// 起 jsl.exe；未启用时直接返回 true
    bool start();

    /// 停 jsl.exe
    void stop();

    /// 把一个 QNAM 登记进来（只影响这个对象，不动全局代理）
    void applyTo(QNetworkAccessManager *nam);

    /// 开关变化后重新应用到所有已登记的 QNAM
    void reapply();

signals:
    void stateChanged(bool running);
    void errorOccurred(const QString &message);

private:
    QString helperPath() const;
    QString configPath() const;
    bool writeConfig(QString *error) const;
    static void applyProxy(QNetworkAccessManager *nam);

    QProcess *m_proc = nullptr;
    QList<QPointer<QNetworkAccessManager>> m_nams;
    bool m_enabled = false;
    bool m_running = false;
    QString m_server;
    QString m_psk;
};
