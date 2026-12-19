package xyz.jsspace.jsspace_client

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.OpenableColumns
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodChannel
import java.io.File

/**
 * 本机分轨的 Flutter 通道：separate / export / cancel / progress。
 * 计算放在后台线程，结果与进度切回主线程回传。
 */
class StemBridge(private val activity: Activity) {

    private val mainHandler = Handler(Looper.getMainLooper())
    private var channel: MethodChannel? = null
    private var current: StemSeparator? = null
    private var pendingPick: MethodChannel.Result? = null

    fun install(messenger: BinaryMessenger) {
        val methodChannel = MethodChannel(messenger, "jsspace/stem")
        channel = methodChannel
        methodChannel.setMethodCallHandler { call, result ->
            when (call.method) {
                "available" -> result.success(true)
                "separate" -> {
                    val path = call.argument<String>("path") ?: ""
                    if (path.isEmpty()) {
                        result.error("stem_failed", "缺少音频文件", null)
                        return@setMethodCallHandler
                    }
                    val worker = StemSeparator(activity.applicationContext)
                    current = worker
                    worker.onProgress = { percent ->
                        mainHandler.post { methodChannel.invokeMethod("progress", percent) }
                    }
                    Thread {
                        try {
                            worker.ensureModel()
                            val output = worker.separate(path)
                            mainHandler.post {
                                result.success(
                                    mapOf(
                                        "vocals" to output.vocals.absolutePath,
                                        "instrumental" to output.instrumental.absolutePath,
                                        "device" to output.device,
                                    ),
                                )
                            }
                        } catch (error: Throwable) {
                            mainHandler.post {
                                result.error(
                                    "stem_failed",
                                    error.message ?: "分轨失败",
                                    null,
                                )
                            }
                        }
                    }.start()
                }

                "cancel" -> {
                    current?.cancel()
                    result.success(true)
                }

                "export" -> {
                    val path = call.argument<String>("path") ?: ""
                    val name = call.argument<String>("name") ?: "音频"
                    val format = call.argument<String>("format") ?: "wav"
                    if (path.isEmpty()) {
                        result.error("export_failed", "缺少文件", null)
                        return@setMethodCallHandler
                    }
                    Thread {
                        try {
                            val worker = StemSeparator(activity.applicationContext)
                            val source = File(path)
                            var target = source
                            var mime = "audio/wav"
                            var fileName = "$name.wav"
                            if (format == "m4a") {
                                val temp = File(activity.cacheDir, "stems/export.m4a")
                                temp.parentFile?.mkdirs()
                                worker.encodeM4a(source, temp)
                                target = temp
                                mime = "audio/mp4"
                                fileName = "$name.m4a"
                            }
                            val uri = worker.export(target, fileName, mime)
                            mainHandler.post { result.success(uri) }
                        } catch (error: Throwable) {
                            mainHandler.post {
                                result.error("export_failed", error.message ?: "导出失败", null)
                            }
                        }
                    }.start()
                }

                "pickAudio" -> {
                    pendingPick?.success(null)
                    pendingPick = result
                    try {
                        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                            addCategory(Intent.CATEGORY_OPENABLE)
                            type = "audio/*"
                        }
                        activity.startActivityForResult(intent, REQUEST_PICK_AUDIO)
                    } catch (error: Throwable) {
                        pendingPick = null
                        result.error("pick_failed", error.message ?: "无法打开文件选择器", null)
                    }
                }

                else -> result.notImplemented()
            }
        }
    }

    /** 由 Activity 转发选择结果；返回 true 表示本桥接已处理。 */
    fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?): Boolean {
        if (requestCode != REQUEST_PICK_AUDIO) {
            return false
        }
        val result = pendingPick
        pendingPick = null
        if (result == null) {
            return true
        }
        val uri = data?.data
        if (resultCode != Activity.RESULT_OK || uri == null) {
            result.success(null)
            return true
        }
        Thread {
            try {
                val path = copyToCache(uri)
                mainHandler.post { result.success(path) }
            } catch (error: Throwable) {
                mainHandler.post {
                    result.error("pick_failed", error.message ?: "读取文件失败", null)
                }
            }
        }.start()
        return true
    }

    /** 把选中的音频复制到缓存目录，供分轨流程按路径读取。 */
    private fun copyToCache(uri: Uri): String {
        val name = queryDisplayName(uri) ?: "picked.m4a"
        var extension = name.substringAfterLast('.', "").lowercase()
        if (extension.isEmpty() || extension.length > 5) {
            extension = "m4a"
        }
        val directory = File(activity.cacheDir, "picked")
        directory.mkdirs()
        val target = File(directory, "source_${System.currentTimeMillis()}.$extension")
        activity.contentResolver.openInputStream(uri).use { input ->
            requireNotNull(input) { "无法打开所选文件" }
            target.outputStream().use { output -> input.copyTo(output) }
        }
        return target.absolutePath
    }

    private fun queryDisplayName(uri: Uri): String? {
        return try {
            activity.contentResolver
                .query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
                ?.use { cursor ->
                    if (cursor.moveToFirst()) cursor.getString(0) else null
                }
        } catch (_: Throwable) {
            null
        }
    }

    companion object {
        private const val REQUEST_PICK_AUDIO = 0x5354
    }
}
