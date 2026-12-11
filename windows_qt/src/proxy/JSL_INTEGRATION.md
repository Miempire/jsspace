# 客户端接入 JSL 私有协议（三处 hook）

> 目标：设置面板里一个开关 + 两行配置，打开后 Xray 的流量自动走 `jsl.exe` 隧道。
> 本目录新增了两个文件：`jsl_tunnel.h` / `jsl_tunnel.cpp`（**没有改动任何现有文件**）。

## 1. 打开开关后，Xray outbound 指向本地隧道

在你的 Xray 配置生成处（Qt 版是 `proxy/xray_core.cpp` 里拼 `vnext` 的地方），把地址换掉：

```cpp
// m_jsl 是 JslTunnel*，构造时 new 出来
if (m_jsl && m_jsl->isEnabled()) {
    vnext["address"] = m_jsl->localHost();   // 127.0.0.1
    vnext["port"]    = m_jsl->tcpPort();     // 15616
    // UDP 走另一个 outbound：m_jsl->udpPort() = 15617，network = "mkcp"
} else {
    vnext["address"] = node.address;
    vnext["port"]    = node.port;
}
```

## 2. 起停顺序

```cpp
// 连接按钮：
if (!m_jsl->start()) {        // false 时已经 emit errorOccurred，UI 弹提示即可
    return;
}
m_proxy->start();

// 断开按钮：
m_proxy->stop();
m_jsl->stop();
```

`JslTunnel::start()` 会把配置写到
`%APPDATA%\JSSpace\JSSpace\jsl-client.conf` 再拉起 `jsl.exe client --config ...`，
进程带 `CREATE_NO_WINDOW`，用户看不到黑框。

## 3. 设置面板（`proxy_settings_dialog.cpp`）

```cpp
auto *box = new QGroupBox(QStringLiteral("私有协议传输（JSL）"), this);
auto *v = new QVBoxLayout(box);

m_jslEnable = new QCheckBox(QStringLiteral("启用私有协议传输"), box);
m_jslServer = new QLineEdit(box);
m_jslPsk    = new QLineEdit(box);
m_jslPsk->setEchoMode(QLineEdit::Password);

m_jslServer->setText(m_jsl->serverAddr());
m_jslPsk->setText(m_jsl->psk());
m_jslEnable->setChecked(m_jsl->isEnabled());

v->addWidget(m_jslEnable);
v->addWidget(new QLabel(QStringLiteral("服务器地址（host:port）")));
v->addWidget(m_jslServer);
v->addWidget(new QLabel(QStringLiteral("预共享密钥（PSK）")));
v->addWidget(m_jslPsk);
layout()->addWidget(box);

// 保存时：
m_jsl->configure(m_jslEnable->isChecked(), m_jslServer->text(), m_jslPsk->text());
```

## 4. 打包

`jsl.exe` 放在客户端安装目录（和主程序同级）。
`installer/JSSpace.iss` 的 `[Files]` 里加一行：

```
Source: "..\bin\jsl.exe"; DestDir: "{app}"; Flags: ignoreversion
```

## 5. 服务端对应的两个值

```
server = 103.236.96.124:39520
psk    = f8bd8ddf136b82c5f664ffb0817df86ef59b78c66243bfb276127a0f2074a261
```

## 6. 不想改代码的临时验证法

客户端「服务器编辑」里把节点地址直接填 `127.0.0.1`、端口 `15616`，
同时在那台机器上跑 `jsl.exe client --config jsl-client.conf`，效果完全一样——
可以先这样验证链路，再决定要不要把开关做进 UI。
