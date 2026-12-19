package xyz.jsspace.jsspace_client

import android.annotation.SuppressLint
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.provider.Settings
import com.ryanheise.audioservice.AudioServiceActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel

/**
 * 在 AudioServiceActivity 基础上增加保活桥接：
 * start/stop 前台推送服务，并接收通知点击携带的站点链接。
 */
class MainActivity : AudioServiceActivity() {

    private var channel: MethodChannel? = null
    private var pendingUrl: String? = null
    private var stemBridge: StemBridge? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        // 冷启动时先取出通知携带的链接，随后交给 Flutter 处理。
        pendingUrl = intent?.getStringExtra(EXTRA_URL)
        super.onCreate(savedInstanceState)
    }

    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        val methodChannel = MethodChannel(flutterEngine.dartExecutor.binaryMessenger, CHANNEL)
        channel = methodChannel
        StemBridge(this).also {
            it.install(flutterEngine.dartExecutor.binaryMessenger)
            stemBridge = it
        }
        methodChannel.setMethodCallHandler { call, result ->
            when (call.method) {
                "start" -> {
                    val baseUrl = call.argument<String>("baseUrl") ?: ""
                    if (baseUrl.isNotEmpty()) {
                        PushForegroundService.start(this, baseUrl)
                        requestIgnoreBatteryOptimizations()
                    }
                    result.success(true)
                }

                "stop" -> {
                    PushForegroundService.stop(this)
                    result.success(true)
                }

                "takePendingUrl" -> {
                    val url = pendingUrl
                    pendingUrl = null
                    result.success(url)
                }

                else -> result.notImplemented()
            }
        }
    }

    /** 分轨页选择本地音频走原生文件选择器，这里转发结果。 */
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        val bridge = stemBridge
        if (bridge != null && bridge.onActivityResult(requestCode, resultCode, data)) {
            return
        }
        super.onActivityResult(requestCode, resultCode, data)
    }

    /** 扫描本机音乐需要的读取权限结果也交给桥接处理。 */
    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray,
    ) {
        val bridge = stemBridge
        if (bridge != null && bridge.onRequestPermissionsResult(requestCode)) {
            return
        }
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        val url = intent.getStringExtra(EXTRA_URL) ?: return
        if (url.isEmpty()) {
            return
        }
        val methodChannel = channel
        if (methodChannel != null) {
            methodChannel.invokeMethod("openUrl", url)
        } else {
            pendingUrl = url
        }
    }

    /** 请求忽略电池优化，降低系统在息屏后冻结后台服务的概率。 */
    @SuppressLint("BatteryLife")
    private fun requestIgnoreBatteryOptimizations() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) {
            return
        }
        try {
            val power = getSystemService(Context.POWER_SERVICE) as PowerManager
            if (power.isIgnoringBatteryOptimizations(packageName)) {
                return
            }
            val intent = Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS)
            intent.data = Uri.parse("package:$packageName")
            startActivity(intent)
        } catch (_: Exception) {
            // 部分定制系统没有该设置页，忽略即可。
        }
    }

    companion object {
        const val CHANNEL = "jsspace/keepalive"
        const val EXTRA_URL = "jsspace_url"
    }
}
