package xyz.jsspace.jsspace_client

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/** 开机后尝试恢复后台推送服务；系统限制启动时静默失败，等待用户再次打开应用。 */
class PushBootReceiver : BroadcastReceiver() {

    override fun onReceive(context: Context, intent: Intent?) {
        if (intent?.action != Intent.ACTION_BOOT_COMPLETED) {
            return
        }
        val baseUrl = context
            .getSharedPreferences("jsspace_keepalive", Context.MODE_PRIVATE)
            .getString("base_url", "") ?: ""
        if (baseUrl.isEmpty()) {
            return
        }
        try {
            PushForegroundService.start(context, baseUrl)
        } catch (_: Exception) {
        }
    }
}
