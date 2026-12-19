package xyz.jsspace.jsspace_client

import android.app.Activity
import android.os.Handler
import android.os.Looper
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

                else -> result.notImplemented()
            }
        }
    }
}
