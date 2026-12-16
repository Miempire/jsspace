package xyz.jsspace.jsspace_client

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.IBinder
import org.json.JSONArray
import org.json.JSONObject
import java.net.HttpURLConnection
import java.net.URL
import kotlin.concurrent.thread

/**
 * 推送前台服务：常驻通知栏，按固定间隔从服务器拉取属于当前账号的推送。
 *
 * 登录 Cookie 由 Flutter 侧写入 SharedPreferences（FlutterSharedPreferences），
 * 服务启动时由 Dart 通过 MethodChannel 传入站点地址。
 */
class PushForegroundService : Service() {

    companion object {
        private const val PREFS_NATIVE = "jsspace_keepalive"
        private const val PREFS_FLUTTER = "FlutterSharedPreferences"
        private const val KEY_BASE_URL = "base_url"
        private const val KEY_COOKIE = "flutter.jsspace_auth_cookie"
        private const val KEY_ENABLED = "flutter.notify_enabled"
        private const val KEY_SOUND = "flutter.notify_sound"
        private const val KEY_VIBRATE = "flutter.notify_vibrate"

        private const val CHANNEL_SERVICE = "jsspace_keepalive"
        private const val CHANNEL_PUSH = "jsspace_push"
        private const val CHANNEL_PUSH_QUIET = "jsspace_push_quiet"
        private const val SERVICE_NOTIFY_ID = 1000
        // 10 秒一轮：站内评论/日程提醒走通知池，间隔太长会明显晚于网页端。
        private const val POLL_INTERVAL_MS = 10_000L
        // 通知池里已经提醒过的条目 id（逗号分隔，只保留最近 200 条）。
        private const val KEY_SEEN_NOTIFICATIONS = "seen_notifications"
        private const val SEEN_LIMIT = 200

        const val ACTION_START = "xyz.jsspace.push.START"
        const val ACTION_STOP = "xyz.jsspace.push.STOP"

        /** 启动前台服务，并把站点地址保存给开机自启使用。 */
        fun start(context: Context, baseUrl: String) {
            context.getSharedPreferences(PREFS_NATIVE, Context.MODE_PRIVATE)
                .edit().putString(KEY_BASE_URL, baseUrl).apply()
            val intent = Intent(context, PushForegroundService::class.java)
                .setAction(ACTION_START)
            try {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    context.startForegroundService(intent)
                } else {
                    context.startService(intent)
                }
            } catch (_: Exception) {
                // 后台启动受限（如 Android 15 开机阶段）时忽略，等待应用再次启动。
            }
        }

        fun stop(context: Context) {
            try {
                context.startService(
                    Intent(context, PushForegroundService::class.java).setAction(ACTION_STOP)
                )
            } catch (_: Exception) {
            }
        }
    }

    @Volatile
    private var running = false
    private var worker: Thread? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            stopSelf()
            return START_NOT_STICKY
        }
        ensureChannels()
        try {
            startForeground(SERVICE_NOTIFY_ID, buildServiceNotification())
        } catch (_: Exception) {
            // 通知权限被系统拒绝时仍保持服务存活。
        }
        if (!running) {
            running = true
            worker = thread(name = "jsspace-push") { loop() }
        }
        return START_STICKY
    }

    override fun onDestroy() {
        running = false
        worker?.interrupt()
        worker = null
        super.onDestroy()
    }

    private fun loop() {
        while (running) {
            try {
                pollOnce()
            } catch (_: InterruptedException) {
                break
            } catch (_: Exception) {
                // 网络或服务端异常时等待下一轮。
            }
            try {
                Thread.sleep(POLL_INTERVAL_MS)
            } catch (_: InterruptedException) {
                break
            }
        }
    }

    private fun pollOnce() {
        val flutter = getSharedPreferences(PREFS_FLUTTER, Context.MODE_PRIVATE)
        val cookie = flutter.getString(KEY_COOKIE, "") ?: ""
        if (cookie.isEmpty()) {
            stopSelf()
            return
        }
        if (!flutter.getBoolean(KEY_ENABLED, true) || !notificationsEnabled()) {
            return
        }
        val base = getSharedPreferences(PREFS_NATIVE, Context.MODE_PRIVATE)
            .getString(KEY_BASE_URL, "") ?: ""
        if (base.isEmpty()) {
            return
        }

        val pending = request("GET", "$base/api/push/pending", cookie, null)
        if (pending.code == HttpURLConnection.HTTP_UNAUTHORIZED ||
            pending.code == HttpURLConnection.HTTP_FORBIDDEN
        ) {
            // 登录态失效：清理 Cookie 并退出后台服务，等重新登录后再启动。
            flutter.edit().remove(KEY_COOKIE).apply()
            stopSelf()
            return
        }
        if (pending.code != HttpURLConnection.HTTP_OK) {
            pollNotifications(base, cookie, flutter)
            return
        }
        if (!pending.contentType.contains("application/json")) {
            pollNotifications(base, cookie, flutter)
            return
        }

        val sound = flutter.getBoolean(KEY_SOUND, true)
        val vibrate = flutter.getBoolean(KEY_VIBRATE, true)
        val items = try {
            JSONObject(pending.body).optJSONArray("items")
        } catch (_: Exception) {
            null
        }
        if (items != null && items.length() > 0) {
            val acked = ArrayList<String>()
            for (index in 0 until items.length()) {
                val item = items.optJSONObject(index) ?: continue
                val title = item.optString("title", "")
                if (title.isEmpty()) {
                    continue
                }
                val id = item.optString("id", "")
                showPushNotification(
                    id = id,
                    title = title,
                    body = item.optString("body", ""),
                    url = item.optString("url", ""),
                    sound = sound,
                    vibrate = vibrate,
                )
                if (id.isNotEmpty()) {
                    acked.add(id)
                }
            }
            if (acked.isNotEmpty()) {
                val payload = JSONObject().put("ids", JSONArray(acked)).toString()
                request("POST", "$base/api/push/ack", cookie, payload)
            }
        }

        // 站内通知池（评论、回复、日程提醒）与推送池是两套数据，这里一并拉取，
        // 保证应用在后台时也能及时收到站点通知。
        pollNotifications(base, cookie, flutter)
    }

    /** 拉取站内通知池；已提醒过的 id 记录在本地，避免重复弹窗。 */
    private fun pollNotifications(
        base: String,
        cookie: String,
        flutter: android.content.SharedPreferences,
    ) {
        val result = request("GET", "$base/api/notifications?unread=true&take=10", cookie, null)
        if (result.code != HttpURLConnection.HTTP_OK ||
            !result.contentType.contains("application/json")
        ) {
            return
        }
        val items = try {
            JSONObject(result.body).optJSONArray("items")
        } catch (_: Exception) {
            null
        } ?: return
        if (items.length() == 0) {
            return
        }

        val prefs = getSharedPreferences(PREFS_NATIVE, Context.MODE_PRIVATE)
        val stored = prefs.getString(KEY_SEEN_NOTIFICATIONS, "") ?: ""
        val seen = stored.split(',').filter { it.isNotEmpty() }.toMutableList()
        val seenLookup = seen.toHashSet()
        val sound = flutter.getBoolean(KEY_SOUND, true)
        val vibrate = flutter.getBoolean(KEY_VIBRATE, true)
        var changed = false
        for (index in 0 until items.length()) {
            val item = items.optJSONObject(index) ?: continue
            val id = item.optString("id", "")
            val title = item.optString("title", "")
            if (id.isEmpty() || title.isEmpty() || seenLookup.contains(id)) {
                continue
            }
            showPushNotification(
                id = id,
                title = title,
                body = item.optString("body", ""),
                url = item.optString("url", ""),
                sound = sound,
                vibrate = vibrate,
            )
            seen.add(id)
            seenLookup.add(id)
            changed = true
        }
        if (!changed) {
            return
        }
        val trimmed = if (seen.size > SEEN_LIMIT) seen.subList(seen.size - SEEN_LIMIT, seen.size) else seen
        prefs.edit().putString(KEY_SEEN_NOTIFICATIONS, trimmed.joinToString(",")).apply()
    }

    private fun request(
        method: String,
        url: String,
        cookie: String,
        body: String?,
    ): Response {
        val connection = URL(url).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 15_000
            connection.requestMethod = method
            connection.setRequestProperty("Cookie", cookie)
            connection.setRequestProperty("Accept", "application/json")
            if (body != null) {
                connection.doOutput = true
                connection.setRequestProperty("Content-Type", "application/json; charset=utf-8")
                connection.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
            }
            val code = connection.responseCode
            val contentType = connection.contentType ?: ""
            val stream = if (code in 200..299) connection.inputStream else connection.errorStream
            val text = stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() } ?: ""
            return Response(code, contentType, text)
        } finally {
            connection.disconnect()
        }
    }

    private fun notificationsEnabled(): Boolean {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N) {
            return true
        }
        val manager = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        return manager.areNotificationsEnabled()
    }

    private fun ensureChannels() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
            return
        }
        val manager = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        manager.createNotificationChannel(
            NotificationChannel(
                CHANNEL_SERVICE,
                "后台常驻",
                NotificationManager.IMPORTANCE_LOW,
            ).apply {
                description = "保持客户端在后台接收站点推送"
                setShowBadge(false)
            }
        )
        manager.createNotificationChannel(
            NotificationChannel(
                CHANNEL_PUSH,
                "推送通知",
                NotificationManager.IMPORTANCE_HIGH,
            )
        )
        manager.createNotificationChannel(
            NotificationChannel(
                CHANNEL_PUSH_QUIET,
                "推送通知（静音）",
                NotificationManager.IMPORTANCE_HIGH,
            ).apply {
                setSound(null, null)
                enableVibration(false)
            }
        )
    }

    @Suppress("DEPRECATION")
    private fun buildServiceNotification(): Notification {
        val open = PendingIntent.getActivity(
            this,
            0,
            Intent(this, MainActivity::class.java).apply {
                flags = Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP
            },
            pendingFlags(),
        )
        val builder = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            Notification.Builder(this, CHANNEL_SERVICE)
        } else {
            Notification.Builder(this)
        }
        return builder
            .setContentTitle("静水空间")
            .setContentText("正在后台接收通知")
            .setSmallIcon(R.mipmap.ic_launcher)
            .setOngoing(true)
            .setContentIntent(open)
            .build()
    }

    @Suppress("DEPRECATION")
    private fun showPushNotification(
        id: String,
        title: String,
        body: String,
        url: String,
        sound: Boolean,
        vibrate: Boolean,
    ) {
        val intent = Intent(this, MainActivity::class.java).apply {
            flags = Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP
            if (url.isNotEmpty()) {
                putExtra(MainActivity.EXTRA_URL, url)
            }
        }
        val notifyId = if (id.isEmpty()) {
            (System.currentTimeMillis() and 0x7fffffff).toInt()
        } else {
            id.hashCode() and 0x7fffffff
        }
        val pending = PendingIntent.getActivity(this, notifyId, intent, pendingFlags())
        val builder = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            Notification.Builder(
                this,
                if (sound) CHANNEL_PUSH else CHANNEL_PUSH_QUIET,
            )
        } else {
            Notification.Builder(this)
        }
        var defaults = 0
        if (sound) {
            defaults = defaults or Notification.DEFAULT_SOUND
        }
        if (vibrate) {
            defaults = defaults or Notification.DEFAULT_VIBRATE
        }
        val notification = builder
            .setContentTitle(title)
            .setContentText(body)
            .setStyle(Notification.BigTextStyle().bigText(body))
            .setSmallIcon(R.mipmap.ic_launcher)
            .setAutoCancel(true)
            .setDefaults(defaults)
            .setContentIntent(pending)
            .build()

        try {
            val manager = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            manager.notify(notifyId, notification)
        } catch (_: Exception) {
        }
    }

    private fun pendingFlags(): Int =
        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE

    private data class Response(
        val code: Int,
        val contentType: String,
        val body: String,
    )
}
