# JSLink —— 私有协议传输套件（Xray 外层封装）

> 一套「设置里一键开关」的特殊连接方式：把 Xray 的流量整条塞进一个**没有任何 HTTP/HTTPS 特征**的自研协议里，
> 主动探测拿不到任何指纹，被动 DPI 看不到可匹配字段。
> 服务端已按你的 NAT 环境配好：**外网 `103.236.96.124:39520` → 内网 `5616`，同端口 TCP + UDP**。

```
浏览器 / 应用
   │
   ▼
Xray(socks 10888)  ── VLESS over TCP ──┐
                                       │  127.0.0.1:15616   ← 本地明文入口
                                 ┌─────▼─────┐
                                 │ jsl client│  私有协议（AEAD 封装）
                                 └─────┬─────┘
      ══════ 公网 103.236.96.124:39520 ══ NAT ══ 内网 :5616 ══════
                                 ┌─────▼─────┐
                                 │ jsl server│
                                 └─────┬─────┘
                                 127.0.0.1:5617
                                       │
                                 Xray VLESS inbound → freedom → 互联网
```

## 目录

| 路径 | 内容 |
|---|---|
| `docs/protocol.md` | 协议规格（握手、AEAD、帧、UDP 承载、抗探测行为） |
| **`dotnet/Jsl/`** | **.NET 10 实现（服务端 + 客户端 + genpsk），已编译、已实测** |
| `cmd/jsl/main.go` | Go 实现（单二进制，服务端 + 客户端；本机无 Go 工具链，未编译） |
| `ref/jsl_ref.py` | Python 参考实现（本机跑通端到端，可做对照） |
| `configs/xray-server.json` | 服务端 Xray（VLESS-TCP 5617 + VLESS-mKCP 5620） |
| `configs/xray-client.json` | 客户端 Xray（socks 10888 → 指向本地 JSL） |
| `test/e2e.ps1` / `test/e2e-net.ps1` | 端到端测试（Python 版 / .NET 版，全部 PASS） |
| `out/linux/jsl` · `out/win/jsl.exe` · `out/win-sc/jsl.exe` | 已发布产物（框架依赖 / 自包含单文件） |
| `deploy/jsl.conf` · `deploy/windows/install-service.ps1` | Windows 服务器配置模板 + 服务安装脚本 |
| `windows/README.md` | Windows 客户端「设置项 + 启动隧道」接入代码 |
| `android/README.md` + `android/jsl/` | Android gomobile 库 + VpnService 接法 |

## 一、服务器部署（NAT 后面的那台）

```bash
# 1. 生成 PSK（客户端/服务端共用，32 字节）
./jsl genpsk
# -> 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff

# 2. 起 Xray（只监听本地，不对外）
xray run -c configs/xray-server.json

# 3. 起 JSL 服务端：监听内网 5616，NAT 会把它映射成 103.236.96.124:39520
./jsl server \
    --listen 0.0.0.0:5616 \
    --upstream 127.0.0.1:5617 \
    --udp-upstream 127.0.0.1:5620 \
    --lure 127.0.0.1:8080 \
    --pad-max 96 \
    --psk <你的PSK>
```

- `--lure 127.0.0.1:8080`：**关键**。探测者发来 `GET / HTTP/1.1` 时，连接会被接到这个诱饵站点，看到的是一个正常网站；
  不配就静默关闭、一个字节都不回（两种都测过）。
- `--pad-max 96`：每帧随机填充 0–96 字节，打掉长度指纹。

systemd（可换 nssm / Win 服务）：

```ini
[Unit]
Description=jsl
After=network.target

[Service]
ExecStart=/opt/jsl/jsl server --listen 0.0.0.0:5616 --upstream 127.0.0.1:5617 \
          --udp-upstream 127.0.0.1:5620 --lure 127.0.0.1:8080 --pad-max 96 --psk ${JSL_PSK}
EnvironmentFile=/etc/jsl.env
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
```

## 二、客户端（Windows / Android）

两端都是同一件事：

1. 起 `jsl client`，把 `127.0.0.1:15616`(TCP) / `127.0.0.1:15617`(UDP) 留给 Xray；
2. 把 Xray 的 outbound `address/port` 指到这两个本地端口；
3. 设置面板里给一个开关 + 服务器地址 + PSK 三个字段。

```bash
jsl client --listen 127.0.0.1:15616 --udp-listen 127.0.0.1:15617 \
           --server 103.236.96.124:39520 --psk <你的PSK> --pad-max 96
```

Xray 客户端配置里就两处（`configs/xray-client.json` 已写好）：

```json
"outbounds": [
  { "tag": "jsl-tcp", "protocol": "vless",
    "settings": { "vnext": [{ "address": "127.0.0.1", "port": 15616,
                  "users": [{ "id": "<UUID>", "encryption": "none" }] }] },
    "streamSettings": { "network": "tcp", "security": "none" } },
  { "tag": "jsl-udp", "protocol": "vless",
    "settings": { "vnext": [{ "address": "127.0.0.1", "port": 15617,
                  "users": [{ "id": "<UUID>", "encryption": "none" }] }] },
    "streamSettings": { "network": "mkcp", "security": "none",
      "kcpSettings": { "header": { "type": "wechat-video" }, "seed": "aXBsYW5lLXNlZWQtMjAyNg" } } }
],
"routing": { "rules": [
  { "type": "field", "network": "udp", "outboundTag": "jsl-udp" },
  { "type": "field", "network": "tcp", "outboundTag": "jsl-tcp" }
]}
```

## 三、Windows 服务器部署（.NET 10）

### 3.1 产物

| 文件 | 大小 | 说明 |
|---|---|---|
| `out/win-sc/jsl.exe` | 37.6 MB | **自包含单文件**，目标机不装 .NET 也能跑 |
| `out/win/jsl.exe` | 216 KB | 框架依赖，目标机有 .NET 10 运行时即可 |
| `out/linux/jsl` | 125 KB | Linux 用 |

自己编：

```powershell
cd jslink
dotnet publish dotnet/Jsl/Jsl.csproj -c Release -r win-x64 --self-contained true `
    -p:PublishSingleFile=true -p:EnableCompressionInSingleFile=true -o out/win-sc
```

### 3.2 目录结构

```
C:\jsl\
├── jsl.exe            ← out\win-sc\jsl.exe
├── jsl.conf           ← deploy\jsl.conf（改 listen / psk / lure）
├── jsl.log            ← 服务日志（自动追加）
└── install-service.ps1 / uninstall-service.ps1   ← deploy\windows\
```

`jsl.conf` 就六个键：

```ini
listen=0.0.0.0:5616
upstream=127.0.0.1:5617
udp-upstream=127.0.0.1:5620
lure=127.0.0.1:8080
pad-max=96
psk=<jsl.exe genpsk 生成的 64 位 hex>
```

### 3.3 装成 Windows 服务（推荐）

```powershell
# 管理员 PowerShell
cd C:\jsl
powershell -ExecutionPolicy Bypass -File install-service.ps1
```

脚本做五件事：复制文件 → `New-Service` 注册（`jsl.exe service --config ... --log ...`）→
失败自动重启（`sc failure ... restart/5000` ×3）→ 放行 5616 的 **TCP 和 UDP** 入站 → 启动并打印监听状态。

```powershell
Get-Service JSL                # Running
Get-NetTCPConnection -LocalPort 5616 -State Listen
Get-NetUDPEndpoint  -LocalPort 5616
Get-Content C:\jsl\jsl.log -Tail 20
Stop-Service JSL               # 停止
powershell -File uninstall-service.ps1   # 卸载（带 -KeepFiles 保留文件）
```

没有管理员权限、或只想临时跑一下：

```powershell
cd C:\jsl
.\jsl.exe server --config .\jsl.conf          # 前台，Ctrl+C 结束
.\jsl.exe server --config .\jsl.conf --listen 0.0.0.0:5616 --pad-max 0   # 命令行覆盖 conf
```

### 3.4 自检

```powershell
.\jsl.exe genpsk                              # 生成 PSK，两端一致
Test-NetConnection 127.0.0.1 -Port 5616       # 本机 TCP 通
# 主动探测：应该收到诱饵站点的页面（或 0 字节）
curl.exe -sS -m 5 http://127.0.0.1:5616/
```

服务模式下如果 `sc.exe start` 报 1053，通常是 `jsl.conf` 里 `psk` 没填或端口被占——
用 `.\jsl.exe server --config .\jsl.conf` 前台跑一次，错误会直接打在控制台。

## 四、验证（本机实测结果）

`powershell -File test/e2e-net.ps1`（.NET 10 服务端/客户端）：

| 测试 | 内容 | 结果 |
|---|---|---|
| TEST 1 | .NET 服务端 + Python 客户端，curl 走 socks5 → xray → JSL → xray → 互联网（真实 HTTPS） | **PASS** 拿到 `Example Domain` |
| TEST 2 | 对 5616 发 `GET / HTTP/1.1` 主动探测（开 `--lure`） | **PASS** 收到 `HTTP/1.0 200 OK`，58B 请求被原样重放进诱饵站 |
| TEST 3 | UDP：Python 客户端 → .NET 服务端 → 回显 | **PASS** `ECHO:PING-PY` |
| TEST 4 | 错误 PSK 建链 | **PASS** 静默关闭，0 字节回包 |
| TEST 5 | .NET 客户端 → .NET 服务端，裸 TCP 回显 | **PASS** `TCPECHO:HELLO-NET` |
| TEST 6 | UDP：.NET 客户端 → .NET 服务端 → 回显 | **PASS** `ECHO:PING-NET` |

`powershell -File test/e2e.ps1`（Python 参考实现）同样 5/5 PASS，作为协议对照。

## 五、为什么能绕开 HTTP/HTTPS 探测与重置

| 探测手段 | 为什么会失效 |
|---|---|
| 匹配 `GET` / `Host:` / `CONNECT` 明文 | 首字节起就是 12 字节随机 nonce + AEAD 密文，**流里没有任何可匹配字符串** |
| 匹配 TLS ClientHello / SNI | 协议根本不是 TLS，也不伪装成 TLS，握手包体是纯随机 |
| 主动连接发 HTTP 看回包 | 解密失败 → 挂诱饵站点或直接静默关，**不会回 400/404/任何 banner** |
| 固定 magic 指纹 | magic 在密文里；线上每个包的前 12 字节都不同 |
| 长度指纹 | `--pad-max` 随机填充 |
| 重放 | 握手带 `ts`（±180s）+ 每包随机 nonce 派生密钥，跨窗即丢 |
| TCP RST 注入 | 握手前没有任何明文，注入方拿不到握手位置；UDP 走 mKCP 根本不走 TCP |

## 六、运维

- **换 PSK**：两端同时改、重启即可，不换端口；泄漏就立刻轮换。
- **UDP 被 QoS**：把 `routing` 里的 udp 规则去掉，全部走 TCP（mKCP 掉速但能活）。
- **想再隐蔽一点**：`--lure` 指向一个真实的静态站；再给 `--pad-max 128`。
- **端口变了**：只改客户端 `--server` 与 Xray 端口，协议无关。

## 七、注意

- **Xray 26 的 freedom 默认拦截私网目标**（日志：`target blocked by a finalrule`）。测试时把回源放到公网即可；
  若要回源到内网，服务端 outbound 需要加一条允许私网的规则。
- **服务器上的落地版本用 `dotnet/`**：本机 .NET SDK 10.0.401 编译通过、6 项端到端全部 PASS，`out/linux/jsl` 可直接 scp 上去用。
- Go 版（`cmd/jsl`）本机没有 Go 工具链，**未在本机编译**；协议与 .NET/Python 逐函数一致，需要时 `go build ./cmd/jsl`。
- Android 侧用 `android/jsl`（gomobile bind），逻辑与 .NET 客户端同源。
