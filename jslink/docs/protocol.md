# JSL v1 —— 私有协议规格

> 目标：让隧道流量在网络上**没有任何 HTTP / TLS 特征**，主动探测拿不到任何可识别的响应，从而绕开基于
> HTTP Host/SNI/UA 指纹的封锁与基于特征的 RST 重置。
> 定位：Xray 的**外层封装**，不替代 Xray。Xray 照旧跑 VLESS/VMess，JSL 只负责把这条 TCP/UDP 流变成「看不懂的字节」。

## 1. 威胁模型

| 对手能力 | 本协议的对策 |
|---|---|
| 被动 DPI 匹配 `GET /`、`Host:`、TLS ClientHello、固定 magic | 线上**零明文结构**：每个包 = 12B 随机 nonce + AEAD 密文，首字节均匀随机 |
| 主动探测（连上去发 HTTP/TLS，看回包指纹） | 解密失败 → **不回任何字节**（或按配置转发到诱饵站点），不产生 HTTP 错误页/RST 特征 |
| 重放攻击 | 握手带时间戳（±180s）+ 随机 nonce 派生密钥，重放包解密出的时间戳超窗即丢弃 |
| 长度指纹 | `pad_len` 随机填充 + 可选定长模式（`--pad-max`） |
| 端口级 UDP 封锁 | 同一端口同时提供 TCP 流与 UDP 数据报两种承载 |

## 2. 密钥

```
PSK        : 32 字节（hex 配置），客户端/服务端共享
HKDF-SHA256: 标准 extract + expand，L=32
```

派生：

| 用途 | HKDF(secret=PSK, salt=?, info=?) |
|---|---|
| 握手包 | salt = 该包的 12B nonce，info = `jsl/v1/hs` |
| 客户端→服务端数据 | salt = `cnonce`，info = `jsl/v1/c2s` |
| 服务端→客户端数据 | salt = `snonce`，info = `jsl/v1/s2c` |
| UDP 数据报 | salt = 该报的 12B nonce，info = `jsl/v1/udp` |

因为 salt 取每个包自己的随机 nonce，**每个包的密钥都不同**，所以 GCM 的 nonce 固定用 12 字节全零也安全（密钥已经唯一）。

## 3. TCP 记录层

TCP 是字节流，所有内容按记录切分：

```
record := u16_be(body_len) || body
```

- 握手阶段：`body = nonce(12) || AES-256-GCM(明文)`
- 数据阶段：`body = AES-256-GCM(明文)`，GCM nonce = 12 字节大端计数器，双方各自从 1 开始递增

### 3.1 握手 Hello（客户端 → 服务端，第 1 个记录）

明文：

```
0   .. 3    magic     "JSL1"        （在密文里，线上看不到）
4            version   0x01
5            type      0x01
6   .. 7     pad_len   u16
8   .. 15    ts        u64 unix 秒
16  .. 27    cnonce    12B 随机
28  ..       padding   pad_len 随机字节
```

### 3.2 握手 Ack（服务端 → 客户端）

```
0 .. 3   "JSL1" | 4 version | 5 type=0x02 | 6..7 pad_len | 8..15 ts | 16..27 snonce | padding
```

### 3.3 数据帧

解密后的明文：

```
0            type     0x10 DATA / 0x11 FIN / 0x12 PING / 0x13 PONG
1            pad_len  u8
2 .. 2+pad   padding  随机字节
...          payload
```

## 4. UDP 承载

单个数据报自包含，无需握手：

```
datagram := nonce(12) || AES-256-GCM( "JSLU" | flow_id(u32) | seq(u64) | payload )
```

- `flow_id`：客户端为每个本地源端口分配，服务端据此维护 5 元组 → 上游 UDP socket 的映射
- `seq`：单调递增，服务端对同一 flow 做 64 位滑动窗口去重
- 无握手 + 单报 AEAD ⇒ 丢包不影响其它报文，天然适配 mKCP / QUIC

## 5. 服务端行为（抗探测）

```
accept(conn):
    first = read_record()                       # 最多等 3s
    pt = open(psk, first, "hs")
    if 失败:
        if lure_addr:  splice(conn, dial(lure_addr))   # 装成一个正常网站
        else:          sleep(rand 200~800ms); close()  # 一个字节都不回
        return
    ack = seal(ack_msg)
    write_record(ack)
    upstream = dial(tcp_upstream)               # 默认 127.0.0.1:5617 → Xray VLESS
    pump(conn, upstream)
```

主动探测器无论发 `GET / HTTP/1.1`、`\x16\x03\x01` 还是空连接，**都拿不到任何可识别响应**。

## 6. 与 Xray 的衔接

```
浏览器 → Xray(socks 10888)
        → VLESS over TCP（无 TLS，明文）
        → JSL client 本地监听 127.0.0.1:15616
        → JSL 加密流
   ==== 公网 NAT 103.236.96.124:39520 → 内网 :5616 ====
        → JSL server
        → 127.0.0.1:5617 Xray VLESS inbound
        → freedom
```

Xray 完全不需要改配置结构，只是把 outbound 的 `address:port` 指向本地 JSL。
