package xyz.jsspace.jsspace_client

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.OpenableColumns
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodChannel
import java.io.ByteArrayOutputStream
import kotlin.concurrent.thread

/**
 * Android port of the Windows MiniAppSportBridge.
 * Currently exposes the GPX file picker used by sport.pickGpx. HTTPS requests for
 * sport.http are performed in Dart (MiniAppRunner) so no platform plugin is needed.
 */
class MiniAppSportBridge(private val activity: Activity) {
    private var channel: MethodChannel? = null
    private var pending: MethodChannel.Result? = null

    fun install(messenger: BinaryMessenger) {
        val methodChannel = MethodChannel(messenger, CHANNEL)
        channel = methodChannel
        methodChannel.setMethodCallHandler { call, result ->
            when (call.method) {
                "pickGpx" -> pickGpx(result)
                else -> result.notImplemented()
            }
        }
    }

    fun dispose() {
        val result = pending
        pending = null
        result?.success(mapOf("error" to "cancelled"))
        channel?.setMethodCallHandler(null)
        channel = null
    }

    private fun pickGpx(result: MethodChannel.Result) {
        if (pending != null) {
            result.error("busy", "busy", null)
            return
        }
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        pending = result
        try {
            activity.startActivityForResult(intent, REQUEST_PICK_GPX)
        } catch (e: Exception) {
            pending = null
            result.error("read_failed", e.message, null)
        }
    }

    fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?): Boolean {
        if (requestCode != REQUEST_PICK_GPX) return false
        val result = pending ?: return true
        pending = null
        if (resultCode != Activity.RESULT_OK || data?.data == null) {
            result.success(mapOf("error" to "cancelled"))
            return true
        }
        val uri = data.data!!
        thread {
            val payload = readGpx(uri)
            Handler(Looper.getMainLooper()).post { result.success(payload) }
        }
        return true
    }

    private fun readGpx(uri: Uri): Map<String, Any> {
        return try {
            val name = queryName(uri) ?: "track.gpx"
            if (!name.lowercase().endsWith(".gpx")) {
                return mapOf("error" to "invalid_file")
            }
            val input = activity.contentResolver.openInputStream(uri)
                ?: return mapOf("error" to "read_failed")
            val limit = 4 * 1024 * 1024
            val out = ByteArrayOutputStream()
            val buffer = ByteArray(8192)
            var total = 0
            input.use { stream ->
                while (true) {
                    val read = stream.read(buffer)
                    if (read < 0) break
                    total += read
                    if (total > limit) return mapOf("error" to "invalid_file")
                    out.write(buffer, 0, read)
                }
            }
            if (total == 0) return mapOf("error" to "invalid_file")
            mapOf("name" to name, "text" to String(out.toByteArray(), Charsets.UTF_8))
        } catch (_: Exception) {
            mapOf("error" to "read_failed")
        }
    }

    private fun queryName(uri: Uri): String? {
        try {
            activity.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
                ?.use { cursor ->
                    if (cursor.moveToFirst()) {
                        val index = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                        if (index >= 0) {
                            val value = cursor.getString(index)
                            if (!value.isNullOrBlank()) return value
                        }
                    }
                }
        } catch (_: Exception) { /* fall through */ }
        return uri.lastPathSegment
    }

    companion object {
        private const val CHANNEL = "jsspace/sport"
        private const val REQUEST_PICK_GPX = 0x5350
    }
}
