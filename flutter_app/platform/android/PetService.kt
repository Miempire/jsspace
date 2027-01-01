package xyz.jsspace.jsspace_client

import android.app.*
import android.content.Intent
import android.content.res.Configuration
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import io.flutter.plugin.common.MethodChannel
import org.json.JSONObject
import java.lang.ref.WeakReference
import java.util.UUID

class PetService : Service() {
    private val pets = linkedMapOf<String, PetOverlay>()

    companion object {
        private const val CHANNEL = "jsspace_pet"
        private const val STOP = "xyz.jsspace.closePets"
        private var running: PetService? = null
        private val queue = mutableMapOf<String, Pair<JSONObject, MethodChannel.Result>>()
        private var events = WeakReference<MethodChannel>(null)

        fun install(activity: Activity, channel: MethodChannel, assets: PetAssets, models: PetModels) {
            events = WeakReference(channel)
            channel.setMethodCallHandler { call, result ->
                try {
                    val p = JSONObject(call.arguments as? Map<*, *> ?: emptyMap<String, Any>())
                    val method = call.method
                    val allowed = Settings.canDrawOverlays(activity)
                    if (!allowed) running?.shutdown()
                    when {
                        method == "overlay.status" -> result.success(allowed)
                        method == "overlay.request" -> {
                            if (!allowed) {
                                val intent = Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                                    Uri.parse("package:${activity.packageName}"))
                                if (intent.resolveActivity(activity.packageManager) == null) intent.data = null
                                activity.startActivity(intent)
                            }
                            result.success(allowed)
                        }
                        method.startsWith("assets.") -> assets.handle(method, p, result)
                        method == "live2d.available" -> result.success(PetLive2D.capabilities(activity))
                        method == "live2d.pickModel" -> models.pick(result)
                        method == "live2d.removeModel" -> {
                            val name = p.getString("name")
                            check(running?.pets?.values?.none { it.live?.name == name } != false &&
                                queue.values.none { it.first.optString("model") == name }) { "请先关闭正在使用的模型" }
                            PetLive2D.remove(activity, name)
                            result.success(mapOf("name" to name))
                        }
                        method == "window.list" -> result.success(running?.pets?.values?.map { it.state() } ?: emptyList<Any>())
                        method == "pet.create" || method == "window.create" || method == "live2d.create" -> {
                            check(allowed) { "请先在「我的 → 桌宠」授权悬浮窗" }
                            if (method == "live2d.create" || p.optString("mode") == "live2d") {
                                val name = p.optString("model").ifBlank { p.optString("dir").ifBlank { "Haru" } }
                                val existing = running?.pets?.get(p.optString("id"))
                                if (existing?.live?.name == name && existing.live?.loaded == true) {
                                    result.success(existing.state())
                                    return@setMethodCallHandler
                                }
                                p.put("mode", "live2d").put("model", name).put("transparent", true)
                                if (!p.has("width")) p.put("width", 300)
                                if (!p.has("height")) p.put("height", 400)
                            }
                            check(activity.hasWindowFocus()) { "请在应用前台启动桌宠" }
                            check(queue.size + (running?.pets?.size ?: 0) < 4) { "最多同时运行四个桌宠" }
                            val token = UUID.randomUUID().toString()
                            val intent = Intent(activity, PetService::class.java).putExtra("token", token)
                            if (Build.VERSION.SDK_INT >= 26) activity.startForegroundService(intent)
                            else activity.startService(intent)
                            queue[token] = p to result
                            Handler(Looper.getMainLooper()).postDelayed({
                                queue.remove(token)?.second?.error("timeout", "桌宠启动超时", null)
                            }, 10000)
                        }
                        else -> {
                            val pets = running?.pets
                            val id = p.optString("id").ifBlank { pets?.keys?.lastOrNull().orEmpty() }
                            val pet = pets?.get(id) ?: error("桌宠不存在")
                            if (method.startsWith("live2d.")) {
                                val live = pet.live ?: error("不是 Live2D 桌宠")
                                when (method) {
                                    "live2d.state" -> result.success(pet.state())
                                    "live2d.info" -> result.success(live.info() + ("id" to id))
                                    else -> live.command(method, p, result)
                                }
                                return@setMethodCallHandler
                            }
                            if (method != "pet.state") pet.command(method, p)
                            result.success(if (pets.containsKey(id)) pet.state() else mapOf("id" to id, "closed" to true))
                        }
                    }
                } catch (e: Exception) {
                    result.error("pet", e.message, null)
                }
            }
        }
    }

    override fun onBind(intent: Intent?) = null

    @Suppress("DEPRECATION")
    private fun foreground() {
        val builder = if (Build.VERSION.SDK_INT >= 26) {
            getSystemService(NotificationManager::class.java)!!.createNotificationChannel(
                NotificationChannel(CHANNEL, "桌宠", NotificationManager.IMPORTANCE_LOW))
            Notification.Builder(this, CHANNEL)
        } else Notification.Builder(this)
        val flags = PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        val stop = PendingIntent.getService(this, 831, Intent(this, PetService::class.java).setAction(STOP), flags)
        val open = PendingIntent.getActivity(this, 832, Intent(this, MainActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP), flags)
        startForeground(5831, builder.setContentTitle("静水空间 · 桌宠运行中")
            .setContentText("在「我的 → 桌宠」中管理悬浮窗").setContentIntent(open)
            .setSmallIcon(applicationInfo.icon).setOngoing(true).setOnlyAlertOnce(true)
            .addAction(android.R.drawable.ic_menu_close_clear_cancel, "关闭全部桌宠", stop).build())
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == STOP) {
            shutdown()
            return START_NOT_STICKY
        }
        val request = queue.remove(intent?.getStringExtra("token").orEmpty())
        try {
            foreground()
            running = this
            if (request != null) {
                check(Settings.canDrawOverlays(this)) { "悬浮窗权限已关闭" }
                val p = request.first
                val id = p.optString("id").ifBlank { UUID.randomUUID().toString() }
                require(id.length <= 128 && id !in pets) { "桌宠编号过长或已存在" }
                when (p.optString("mode", "html")) {
                    "sprite" -> require(p.optString("image").isNotEmpty() || (p.optJSONArray("frames")?.length() ?: 0) > 0) { "请选择桌宠图片" }
                    "html" -> require(p.optString("html").length in 1..1048576) { "需要提供不超过 1 MiB 的离线 HTML" }
                    "live2d" -> {
                        check(pets.values.count { it.live != null } < 2) { "最多同时运行两个 Live2D 模型" }
                        PetLive2D.validate(this, p.getString("model"))
                    }
                    else -> error("不支持的桌宠类型")
                }
                val ctx = if (Build.VERSION.SDK_INT >= 30) {
                    val display = getSystemService(android.hardware.display.DisplayManager::class.java)!!
                        .getDisplay(android.view.Display.DEFAULT_DISPLAY) ?: error("无法获取显示屏")
                    createDisplayContext(display).createWindowContext(
                        android.view.WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY, null)
                } else this
                val pet = PetOverlay(ctx, id, p, { events.get()?.invokeMethod("event", it) }, {
                    pets.remove(id)?.dispose()
                    if (pets.isEmpty() && queue.isEmpty()) stopSelf()
                })
                try { pet.attach() } catch (e: Exception) { pet.dispose(); throw e }
                pets[id] = pet
                val live = pet.live
                if (live == null) request.second.success(pet.state())
                else live.start { error ->
                    if (error == null) request.second.success(pet.state())
                    else {
                        if (pets[id] === pet) pet.command("window.close", JSONObject())
                        request.second.error("live2d", error, null)
                    }
                }
            }
        } catch (e: Exception) {
            request?.second?.error("pet", e.message, null)
        }
        if (pets.isEmpty() && queue.isEmpty()) stopSelfResult(startId)
        return START_NOT_STICKY
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        pets.values.toList().forEach { it.reflow() }
    }

    private fun shutdown() {
        queue.values.forEach { it.second.error("closed", "已关闭桌宠", null) }
        queue.clear()
        clearPets()
        stopSelf()
    }

    private fun clearPets() {
        val old = pets.values.toList()
        pets.clear()
        old.forEach { it.dispose() }
    }

    override fun onDestroy() {
        if (running === this) running = null
        clearPets()
        super.onDestroy()
    }
}
