package xyz.jsspace.jsspace_client

import android.annotation.SuppressLint
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.provider.OpenableColumns
import android.provider.Settings
import com.ryanheise.audioservice.AudioServiceActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import kotlin.concurrent.thread

/**
 * 在 AudioServiceActivity 基础上增加保活桥接：
 * start/stop 前台推送服务，并接收通知点击携带的站点链接；
 * 同时接收其他应用通过系统分享面板发来的文本、图片、视频与文件。
 */
class MainActivity : AudioServiceActivity() {

    private var channel: MethodChannel? = null
    private var shareChannel: MethodChannel? = null
    private var pendingUrl: String? = null
    private var pendingShare: String? = null
    private var stemBridge: StemBridge? = null
    private var sportBridge: MiniAppSportBridge? = null
    private val petAssets by lazy { PetAssets(this) }
    private val petModels by lazy { PetModels(this) }
    private var petChannel: MethodChannel? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        // 冷启动时先取出通知携带的链接，随后交给 Flutter 处理。
        pendingUrl = intent?.getStringExtra(EXTRA_URL)
        super.onCreate(savedInstanceState)
        // 从系统分享面板冷启动时解析分享内容。
        handleShareIntent(intent)
    }

    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        petChannel = MethodChannel(flutterEngine.dartExecutor.binaryMessenger, "jsspace/pet").also {
            PetService.install(this, it, petAssets, petModels)
        }
        val methodChannel = MethodChannel(flutterEngine.dartExecutor.binaryMessenger, CHANNEL)
        channel = methodChannel
        val share = MethodChannel(flutterEngine.dartExecutor.binaryMessenger, SHARE_CHANNEL)
        shareChannel = share
        share.setMethodCallHandler { call, result ->
            when (call.method) {
                "takePendingShare" -> {
                    val payload = pendingShare
                    pendingShare = null
                    result.success(payload)
                }

                else -> result.notImplemented()
            }
        }
        StemBridge(this).also {
            it.install(flutterEngine.dartExecutor.binaryMessenger)
            stemBridge = it
        }
        MiniAppSportBridge(this).also {
            it.install(flutterEngine.dartExecutor.binaryMessenger)
            sportBridge = it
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

    override fun cleanUpFlutterEngine(flutterEngine: FlutterEngine) {
        petChannel?.setMethodCallHandler(null)
        petChannel = null
        sportBridge?.dispose()
        sportBridge = null
        super.cleanUpFlutterEngine(flutterEngine)
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        val sport = sportBridge
        if (sport != null && sport.onActivityResult(requestCode, resultCode, data)) {
            return
        }
        if (petAssets.onResult(requestCode, resultCode, data)) return
        if (petModels.onResult(requestCode, resultCode, data)) return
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
        handleShareIntent(intent)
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

    /**
     * 解析系统分享（ACTION_SEND / ACTION_SEND_MULTIPLE）。
     * 内容 Uri 的读取授权只在本次 Intent 生命周期内有效，因此在后台线程里立刻把
     * 文件复制到应用缓存目录，再把文件清单交给 Flutter 处理。
     */
    private fun handleShareIntent(intent: Intent?) {
        if (intent == null) {
            return
        }
        val action = intent.action
        if (action != Intent.ACTION_SEND && action != Intent.ACTION_SEND_MULTIPLE) {
            return
        }
        val type = intent.type ?: ""
        val text = intent.getCharSequenceExtra(Intent.EXTRA_TEXT)?.toString()?.trim().orEmpty()
        val subject = intent.getCharSequenceExtra(Intent.EXTRA_SUBJECT)?.toString()?.trim().orEmpty()
        val uris = ArrayList<Uri>()
        if (action == Intent.ACTION_SEND) {
            val stream: Uri? = if (Build.VERSION.SDK_INT >= 33) {
                intent.getParcelableExtra(Intent.EXTRA_STREAM, Uri::class.java)
            } else {
                @Suppress("DEPRECATION")
                intent.getParcelableExtra(Intent.EXTRA_STREAM)
            }
            if (stream != null) {
                uris.add(stream)
            }
        } else {
            val list: ArrayList<Uri>? = if (Build.VERSION.SDK_INT >= 33) {
                intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri::class.java)
            } else {
                @Suppress("DEPRECATION")
                intent.getParcelableArrayListExtra<Uri>(Intent.EXTRA_STREAM)
            }
            if (list != null) {
                uris.addAll(list)
            }
        }
        // 部分应用只把文件放在 ClipData 里，这里补一次兜底。
        if (uris.isEmpty()) {
            val clip = intent.clipData
            if (clip != null) {
                for (i in 0 until clip.itemCount) {
                    val uri = clip.getItemAt(i).uri
                    if (uri != null) {
                        uris.add(uri)
                    }
                }
            }
        }
        if (text.isEmpty() && uris.isEmpty()) {
            return
        }
        // 清掉已经处理过的内容，避免界面重建时重复触发同一次分享。
        intent.removeExtra(Intent.EXTRA_TEXT)
        intent.removeExtra(Intent.EXTRA_STREAM)
        intent.action = null

        thread(name = "jsspace-share") {
            val payload = buildSharePayload(type, text, subject, uris) ?: return@thread
            pendingShare = payload
            Handler(Looper.getMainLooper()).post {
                shareChannel?.invokeMethod("shareReady", null)
            }
        }
    }

    private fun buildSharePayload(
        type: String,
        text: String,
        subject: String,
        uris: List<Uri>,
    ): String? {
        val files = JSONArray()
        if (uris.isNotEmpty()) {
            val dir = File(cacheDir, "shared")
            // 每次收到新分享都清掉上一次的缓存文件，避免占用存储。
            try {
                dir.listFiles()?.forEach { it.delete() }
            } catch (_: Exception) {
            }
            dir.mkdirs()
            uris.forEachIndexed { index, uri ->
                val entry = copySharedFile(uri, dir, index)
                if (entry != null) {
                    files.put(entry)
                }
            }
        }
        if (text.isEmpty() && files.length() == 0) {
            return null
        }
        return JSONObject()
            .put("text", text)
            .put("subject", subject)
            .put("mime", type)
            .put("files", files)
            .toString()
    }

    private fun copySharedFile(uri: Uri, dir: File, index: Int): JSONObject? {
        return try {
            val resolver = contentResolver
            val mime = resolver.getType(uri) ?: ""
            var name = ""
            try {
                resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
                    if (cursor.moveToFirst()) {
                        val column = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                        if (column >= 0) {
                            name = cursor.getString(column) ?: ""
                        }
                    }
                }
            } catch (_: Exception) {
            }
            if (name.isBlank()) {
                name = uri.lastPathSegment?.substringAfterLast('/') ?: ""
            }
            name = name.replace(Regex("[\\\\/:*?\"<>|\\r\\n]"), "_").trim()
            if (name.isBlank()) {
                name = "shared_$index"
            }
            if (!name.contains('.')) {
                val ext = extensionForMime(mime)
                if (ext.isNotEmpty()) {
                    name += ext
                }
            }
            val target = File(dir, "${System.currentTimeMillis()}_${index}_$name")
            val input = resolver.openInputStream(uri) ?: return null
            input.use { source ->
                target.outputStream().use { sink -> source.copyTo(sink, 256 * 1024) }
            }
            if (target.length() <= 0L) {
                target.delete()
                return null
            }
            JSONObject()
                .put("path", target.absolutePath)
                .put("name", name)
                .put("mime", mime)
                .put("size", target.length())
        } catch (_: Exception) {
            null
        }
    }

    private fun extensionForMime(mime: String): String = when (mime.lowercase()) {
        "image/jpeg", "image/jpg" -> ".jpg"
        "image/png" -> ".png"
        "image/gif" -> ".gif"
        "image/webp" -> ".webp"
        "image/heic", "image/heif" -> ".heic"
        "video/mp4" -> ".mp4"
        "video/quicktime" -> ".mov"
        "video/webm" -> ".webm"
        "video/x-matroska" -> ".mkv"
        "audio/mpeg" -> ".mp3"
        "audio/flac" -> ".flac"
        "audio/wav", "audio/x-wav" -> ".wav"
        "audio/mp4", "audio/m4a", "audio/x-m4a" -> ".m4a"
        "audio/ogg" -> ".ogg"
        "application/pdf" -> ".pdf"
        "application/zip" -> ".zip"
        else -> ""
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
        const val SHARE_CHANNEL = "jsspace/share"
        const val EXTRA_URL = "jsspace_url"
    }
}
