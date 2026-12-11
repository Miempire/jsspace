# Android 客户端接入

两条路，任选：**A. libXray（xray-core 官方 AAR）+ jsl 库**（推荐）；**B. 自编译 xray**。

## 一、编出 jsl 的 AAR

```bash
go install golang.org/x/mobile/cmd/gomobile@latest
gomobile init
cd jslink
gomobile bind -target=android/arm64,android/arm -androidapi 24 -o app/libs/jsl.aar ./android/jsl
```

产物 API（`jsl.Jsl` / `jsl.Jsl$`）：

| 方法 | 说明 |
|---|---|
| `Jsl.version(): String` | 协议版本 |
| `Jsl.running(): Boolean` | 是否在跑 |
| `Jsl.start(listen, udpListen, server, psk): String?` | 起隧道，返回 null 表示成功，否则错误信息 |
| `Jsl.stop()` | 停止 |

## 二、Kotlin 侧：设置项 → 起隧道 → 指 Xray

`SettingsActivity` 里三个控件（跟 Windows 一致）：

```kotlin
data class JslConfig(val enabled: Boolean, val server: String, val psk: String)

class JslSettings(ctx: Context) {
    private val sp = ctx.getSharedPreferences("jsl", Context.MODE_PRIVATE)
    fun load() = JslConfig(
        sp.getBoolean("enabled", false),
        sp.getString("server", "103.236.96.124:39520")!!,
        sp.getString("psk", "")!!
    )
    fun save(c: JslConfig) = sp.edit()
        .putBoolean("enabled", c.enabled)
        .putString("server", c.server)
        .putString("psk", c.psk)
        .apply()
}
```

`VpnService.onStartCommand` 里：

```kotlin
val cfg = JslSettings(this).load()
if (cfg.enabled) {
    val err = Jsl.start(
        "127.0.0.1:15616",      // 本地 TCP 入口
        "127.0.0.1:15617",      // 本地 UDP 入口
        cfg.server,
        cfg.psk
    )
    if (err != null) {
        Log.e("jsl", "start failed: $err")
        stopSelf()
        return START_NOT_STICKY
    }
}

val xrayConfig = buildXrayConfig(cfg)   // 见下
LibXray.runXrayFromJSON("", xrayConfig)

// tun2socks：把 tun 的流量喂给 xray 的 socks 入口
startTun2Socks(fd, "127.0.0.1", 10888)
```

`buildXrayConfig` 的 outbound 就两处分支：

```kotlin
val address = if (cfg.enabled) "127.0.0.1" else node.host
val port    = if (cfg.enabled) 15616       else node.port
```

```json
{
  "log": {"loglevel": "warning"},
  "inbounds": [{"listen":"127.0.0.1","port":10888,"protocol":"socks",
                "settings":{"auth":"noauth","udp":true}}],
  "outbounds": [
    {"tag":"jsl","protocol":"vless",
     "settings":{"vnext":[{"address":"127.0.0.1","port":15616,
                  "users":[{"id":"<UUID>","encryption":"none"}]}]},
     "streamSettings":{"network":"tcp","security":"none"}},
    {"tag":"jsl-udp","protocol":"vless",
     "settings":{"vnext":[{"address":"127.0.0.1","port":15617,
                  "users":[{"id":"<UUID>","encryption":"none"}]}]},
     "streamSettings":{"network":"mkcp","security":"none",
       "kcpSettings":{"header":{"type":"wechat-video"},
       "seed":"aXBsYW5lLXNlZWQtMjAyNg"}}}
  ],
  "routing":{"rules":[
    {"type":"field","network":"udp","outboundTag":"jsl-udp"},
    {"type":"field","network":"tcp","outboundTag":"jsl"}
  ]}
}
```

停止时：

```kotlin
override fun onDestroy() {
    LibXray.stopXray()
    if (Jsl.running()) Jsl.stop()
    super.onDestroy()
}
```

## 三、清单与权限

```xml
<service android:name=".JsVpnService"
         android:permission="android.permission.BIND_VPN_SERVICE"
         android:exported="false">
    <intent-filter>
        <action android:name="android.net.VpnService" />
    </intent-filter>
</service>
```

首次开启走一次 `VpnService.prepare(this)` 授权；`jsl` 只在 `127.0.0.1` 上监听，**不占公网端口、不需要额外权限**。

## 四、注意

- Android 9+ 默认禁止明文 HTTP，socks 到 `127.0.0.1` 不受影响；`network_security_config` 无需放行。
- 省电策略会杀后台：`VpnService` 前台通知 + `START_STICKY`，并在设置页给「常驻」提示。
- 传输层只跟 `--server` 的 TCP/UDP 通信，**切网（4G↔WiFi）后需要 `Jsl.stop(); Jsl.start()` 重连**，
  这一点和 Xray 的 outbound 建链时机对齐即可。
