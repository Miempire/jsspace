# Windows 客户端接入（设置里一键开启）

目标：设置面板加一个 **「私有协议传输（JSL）」** 分组 —— 开关 + 服务器地址 + PSK；
打开后客户端自动拉起 `jsl.exe`，并把 Xray 的 outbound 指到本地入口。

## 一、要改的只有三处

| # | 位置 | 做什么 |
|---|---|---|
| 1 | 设置对话框 | 加控件：`QCheckBox` 开关、`QLineEdit` 服务器、`QLineEdit` PSK（密码态） |
| 2 | 配置存储 | 存 3 个键：`jsl/enabled`、`jsl/server`、`jsl/psk` |
| 3 | Xray 启动前后 | 开关为真时：先起 `jsl.exe` → 生成 xray 配置时把 outbound 改成 `127.0.0.1:15616/15617`；关闭时反向 |

## 二、`JslTunnel`（直接可用的两个文件）

`src/proxy/jsl_tunnel.h`

```cpp
#pragma once
#include <QObject>
#include <QProcess>
#include <QString>

/// 管理 jsl.exe 生命周期：设置里开 → 起进程 → 400ms 内本地端口就绪。
class JslTunnel : public QObject
{
    Q_OBJECT
public:
    explicit JslTunnel(QObject *parent = nullptr);

    bool enabled() const { return m_enabled; }
    QString serverAddr() const { return m_server; }
    QString psk() const { return m_psk; }
    int tcpPort() const { return 15616; }
    int udpPort() const { return 15617; }

    void configure(bool enabled, const QString &server, const QString &psk);
    bool start();        ///< 起 jsl.exe，返回是否成功
    void stop();

signals:
    void stateChanged(bool running);
    void errorOccurred(const QString &message);

private:
    QString helperPath() const;
    QProcess *m_proc = nullptr;
    bool m_enabled = false;
    QString m_server;
    QString m_psk;
    bool m_running = false;
};
```

`src/proxy/jsl_tunnel.cpp`

```cpp
#include "jsl_tunnel.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#ifdef Q_OS_WIN
#include <windows.h>          // CREATE_NO_WINDOW
#endif

JslTunnel::JslTunnel(QObject *parent) : QObject(parent)
{
    QSettings s;
    m_enabled = s.value(QStringLiteral("jsl/enabled"), false).toBool();
    m_server  = s.value(QStringLiteral("jsl/server"),
                        QStringLiteral("103.236.96.124:39520")).toString();
    m_psk     = s.value(QStringLiteral("jsl/psk")).toString();
}

QString JslTunnel::helperPath() const
{
    // 安装目录下随包分发 jsl.exe
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("jsl.exe"));
}

void JslTunnel::configure(bool enabled, const QString &server, const QString &psk)
{
    m_enabled = enabled;
    m_server = server.trimmed();
    m_psk = psk.trimmed();
    QSettings s;
    s.setValue(QStringLiteral("jsl/enabled"), m_enabled);
    s.setValue(QStringLiteral("jsl/server"), m_server);
    s.setValue(QStringLiteral("jsl/psk"), m_psk);
}

bool JslTunnel::start()
{
    if (!m_enabled) {
        return true;                 // 未开启视为成功，调用方照常走直连
    }
    if (m_running) {
        return true;
    }
    if (m_psk.size() < 32) {
        emit errorOccurred(QStringLiteral("PSK 未配置"));
        return false;
    }
    if (!QFileInfo::exists(helperPath())) {
        emit errorOccurred(QStringLiteral("缺少 jsl.exe"));
        return false;
    }

    if (m_proc) {
        m_proc->deleteLater();
    }
    m_proc = new QProcess(this);
    m_proc->setProgram(helperPath());
    m_proc->setArguments({
        QStringLiteral("client"),
        QStringLiteral("--listen"),     QStringLiteral("127.0.0.1:%1").arg(tcpPort()),
        QStringLiteral("--udp-listen"), QStringLiteral("127.0.0.1:%1").arg(udpPort()),
        QStringLiteral("--server"),     m_server,
        QStringLiteral("--pad-max"),    QStringLiteral("96"),
        QStringLiteral("--psk"),        m_psk,
    });
    m_proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) {
        a->flags |= CREATE_NO_WINDOW;   // 不留黑框
    });
    m_proc->start();
    if (!m_proc->waitForStarted(3000)) {
        emit errorOccurred(QStringLiteral("jsl.exe 启动失败"));
        return false;
    }
    m_running = true;
    emit stateChanged(true);
    return true;
}

void JslTunnel::stop()
{
    if (m_proc && m_running) {
        m_proc->terminate();
        if (!m_proc->waitForFinished(1500)) {
            m_proc->kill();
        }
    }
    m_running = false;
    emit stateChanged(false);
}
```

## 三、设置面板（`proxy_settings_dialog.cpp`）

在原有设置布局里插一组：

```cpp
auto *jslBox = new QGroupBox(QStringLiteral("私有协议传输（JSL）"), this);
auto *jslLayout = new QVBoxLayout(jslBox);

m_jslEnable = new QCheckBox(QStringLiteral("启用私有协议传输"), jslBox);
m_jslServer = new QLineEdit(QStringLiteral("103.236.96.124:39520"), jslBox);
m_jslPsk    = new QLineEdit(jslBox);
m_jslPsk->setEchoMode(QLineEdit::Password);
m_jslPsk->setPlaceholderText(QStringLiteral("32 字节 hex 预共享密钥"));

jslLayout->addWidget(m_jslEnable);
jslLayout->addWidget(new QLabel(QStringLiteral("服务器地址")));
jslLayout->addWidget(m_jslServer);
jslLayout->addWidget(new QLabel(QStringLiteral("预共享密钥")));
jslLayout->addWidget(m_jslPsk);
layout()->addWidget(jslBox);
```

保存时：

```cpp
m_jslTunnel->configure(m_jslEnable->isChecked(),
                       m_jslServer->text(),
                       m_jslPsk->text());
```

## 四、Xray 配置生成处（`proxy/xray_core.cpp`）

在拼 outbound 的地方加一个分支：

```cpp
if (m_jsl && m_jsl->enabled()) {
    outbound["streamSettings"] = QJsonObject{
        {"network", "tcp"}, {"security", "none"}
    };
    vnext["address"] = "127.0.0.1";
    vnext["port"]    = m_jsl->tcpPort();     // 15616
} else {
    vnext["address"] = node.address;
    vnext["port"]    = node.port;
}
```

启动顺序：**先 `m_jsl->start()`，成功后再 spawn xray**；关代理时先停 xray 再 `m_jsl->stop()`。

## 五、自检

```powershell
# 单独验证 jsl.exe 是否通
.\jsl.exe client --listen 127.0.0.1:15616 --udp-listen 127.0.0.1:15617 `
                 --server 103.236.96.124:39520 --psk <PSK>
# 另开窗口：直连本地入口应该"什么都不回"（这是对的）
curl.exe -sS -m 3 telnet://127.0.0.1:15616
```

客户端里打开开关后，Xray 日志出现 `dialing TCP to tcp:127.0.0.1:15616` 即为接上。
