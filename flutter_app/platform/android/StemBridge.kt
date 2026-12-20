package xyz.jsspace.jsspace_client

import android.Manifest
import android.app.Activity
import android.content.ClipData
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.provider.MediaStore
import android.provider.OpenableColumns
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import java.io.File

/**
 * 本机分轨与本地音乐的 Flutter 通道：separate / export / cancel / progress /
 * scanMusic / pickAudio / pickAudios。
 * 计算放在后台线程，结果与进度切回主线程回传。
 */
class StemBridge(private val activity: Activity) {

    private val mainHandler = Handler(Looper.getMainLooper())
    /** 正在跑的分轨任务，按音频路径索引：取消时只停对应那一首。 */
    private val workers = HashMap<String, StemSeparator>()
    private var pendingPick: MethodChannel.Result? = null
    private var pendingPickMultiple = false
    private var pendingScan: MethodChannel.Result? = null

    fun install(messenger: BinaryMessenger) {
        // 分轨页与本地音乐页各用一个通道，进度只回传给发起方。
        installChannel(MethodChannel(messenger, "jsspace/stem"))
        installChannel(MethodChannel(messenger, "jsspace/local_music"))
    }

    private fun installChannel(channel: MethodChannel) {
        channel.setMethodCallHandler { call, result -> handle(channel, call, result) }
    }

    private fun handle(channel: MethodChannel, call: MethodCall, result: MethodChannel.Result) {
        when (call.method) {
            "available" -> result.success(true)
            "separate" -> {
                val path = call.argument<String>("path") ?: ""
                if (path.isEmpty()) {
                    result.error("stem_failed", "缺少音频文件", null)
                    return
                }
                val worker = StemSeparator(activity.applicationContext)
                synchronized(workers) { workers[path] = worker }
                worker.onProgress = { percent ->
                    mainHandler.post {
                        channel.invokeMethod(
                            "progress",
                            mapOf("path" to path, "percent" to percent),
                        )
                    }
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
                                    "cached" to output.cached,
                                    "attempts" to output.attempts,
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
                    } finally {
                        synchronized(workers) { workers.remove(path) }
                    }
                }.start()
            }

            "cancel" -> {
                // 传了 path 就只取消那一首，没传则全部取消。
                val path = call.argument<String>("path") ?: ""
                val targets = synchronized(workers) {
                    if (path.isEmpty()) workers.values.toList() else listOfNotNull(workers[path])
                }
                targets.forEach { it.cancel() }
                result.success(true)
            }

            "export" -> {
                val path = call.argument<String>("path") ?: ""
                val name = call.argument<String>("name") ?: "音频"
                val format = call.argument<String>("format") ?: "wav"
                if (path.isEmpty()) {
                    result.error("export_failed", "缺少文件", null)
                    return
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

            "scanMusic" -> {
                if (!hasAudioPermission()) {
                    pendingScan?.success(emptyList<Map<String, Any>>())
                    pendingScan = result
                    requestAudioPermission()
                    return
                }
                Thread {
                    try {
                        val items = scanAudioFiles()
                        mainHandler.post { result.success(items) }
                    } catch (error: Throwable) {
                        mainHandler.post {
                            result.error("scan_failed", error.message ?: "无法扫描本机音乐", null)
                        }
                    }
                }.start()
            }

            "pickAudio" -> {
                pendingPick?.success(null)
                pendingPick = result
                pendingPickMultiple = false
                startPicker(false, result)
            }

            "pickAudios" -> {
                pendingPick?.success(emptyList<String>())
                pendingPick = result
                pendingPickMultiple = true
                startPicker(true, result)
            }

            else -> result.notImplemented()
        }
    }

    private fun startPicker(multiple: Boolean, result: MethodChannel.Result) {
        try {
            val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                addCategory(Intent.CATEGORY_OPENABLE)
                type = "audio/*"
                if (multiple) {
                    putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
                }
            }
            activity.startActivityForResult(intent, REQUEST_PICK_AUDIO)
        } catch (error: Throwable) {
            pendingPick = null
            result.error("pick_failed", error.message ?: "无法打开文件选择器", null)
        }
    }

    /** 由 Activity 转发选择结果；返回 true 表示本桥接已处理。 */
    fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?): Boolean {
        if (requestCode != REQUEST_PICK_AUDIO) {
            return false
        }
        val result = pendingPick
        val multiple = pendingPickMultiple
        pendingPick = null
        pendingPickMultiple = false
        if (result == null) {
            return true
        }
        if (resultCode != Activity.RESULT_OK || data == null) {
            result.success(if (multiple) emptyList<String>() else null)
            return true
        }
        val uris = ArrayList<Uri>()
        val clip: ClipData? = data.clipData
        if (clip != null) {
            for (i in 0 until clip.itemCount) {
                uris.add(clip.getItemAt(i).uri)
            }
        } else {
            data.data?.let { uris.add(it) }
        }
        if (uris.isEmpty()) {
            result.success(if (multiple) emptyList<String>() else null)
            return true
        }
        Thread {
            try {
                val paths = uris.map { copyToLibrary(it) }
                mainHandler.post {
                    result.success(if (multiple) paths else paths.firstOrNull())
                }
            } catch (error: Throwable) {
                mainHandler.post {
                    result.error("pick_failed", error.message ?: "读取文件失败", null)
                }
            }
        }.start()
        return true
    }

    /** 由 Activity 转发权限结果；返回 true 表示本桥接已处理。 */
    fun onRequestPermissionsResult(requestCode: Int): Boolean {
        if (requestCode != REQUEST_SCAN_AUDIO) {
            return false
        }
        val result = pendingScan
        pendingScan = null
        if (result == null) {
            return true
        }
        if (!hasAudioPermission()) {
            result.success(emptyList<Map<String, Any>>())
            return true
        }
        Thread {
            try {
                val items = scanAudioFiles()
                mainHandler.post { result.success(items) }
            } catch (error: Throwable) {
                mainHandler.post {
                    result.error("scan_failed", error.message ?: "无法扫描本机音乐", null)
                }
            }
        }.start()
        return true
    }

    /** 扫描系统音乐目录（MediaStore 音频），返回可直接播放的绝对路径。 */
    private fun scanAudioFiles(): List<Map<String, Any>> {
        val collection = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            MediaStore.Audio.Media.getContentUri(MediaStore.VOLUME_EXTERNAL)
        } else {
            MediaStore.Audio.Media.EXTERNAL_CONTENT_URI
        }
        val projection = arrayOf(
            MediaStore.Audio.Media.DATA,
            MediaStore.Audio.Media.TITLE,
            MediaStore.Audio.Media.DISPLAY_NAME,
            MediaStore.Audio.Media.ARTIST,
            MediaStore.Audio.Media.SIZE,
            MediaStore.Audio.Media.IS_MUSIC,
        )
        val items = ArrayList<Map<String, Any>>()
        val selection = "${MediaStore.Audio.Media.IS_MUSIC}!=0 OR " +
            "${MediaStore.Audio.Media.SIZE}>0"
        activity.contentResolver.query(
            collection,
            projection,
            selection,
            null,
            "${MediaStore.Audio.Media.TITLE} ASC",
        )?.use { cursor ->
            val dataIndex = cursor.getColumnIndex(MediaStore.Audio.Media.DATA)
            val titleIndex = cursor.getColumnIndex(MediaStore.Audio.Media.TITLE)
            val nameIndex = cursor.getColumnIndex(MediaStore.Audio.Media.DISPLAY_NAME)
            val artistIndex = cursor.getColumnIndex(MediaStore.Audio.Media.ARTIST)
            val sizeIndex = cursor.getColumnIndex(MediaStore.Audio.Media.SIZE)
            while (cursor.moveToNext()) {
                val size = if (sizeIndex >= 0) cursor.getLong(sizeIndex) else 0L
                if (size > 0 && size < 256 * 1024) {
                    continue
                }
                val path = if (dataIndex >= 0) cursor.getString(dataIndex) else null
                if (path.isNullOrEmpty() || !File(path).exists()) {
                    continue
                }
                var title = if (titleIndex >= 0) cursor.getString(titleIndex) else null
                if (title.isNullOrBlank()) {
                    title = if (nameIndex >= 0) {
                        cursor.getString(nameIndex)?.replace(Regex("\\.[^.]+$"), "")
                    } else {
                        File(path).nameWithoutExtension
                    }
                }
                val artist = if (artistIndex >= 0) cursor.getString(artistIndex) else null
                items.add(
                    mapOf(
                        "path" to path,
                        "title" to (title ?: ""),
                        "artist" to (artist ?: ""),
                    ),
                )
            }
        }
        return items
    }

    /** 把选中的音频复制到应用私有目录，供播放与分轨按路径读取。 */
    private fun copyToLibrary(uri: Uri): String {
        val name = queryDisplayName(uri) ?: "picked.m4a"
        var extension = name.substringAfterLast('.', "").lowercase()
        if (extension.isEmpty() || extension.length > 5) {
            extension = "m4a"
        }
        val directory = File(activity.filesDir, "local_music")
        directory.mkdirs()
        val target = File(directory, "picked_${System.currentTimeMillis()}.$extension")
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

    private fun audioPermission(): String {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            Manifest.permission.READ_MEDIA_AUDIO
        } else {
            Manifest.permission.READ_EXTERNAL_STORAGE
        }
    }

    private fun hasAudioPermission(): Boolean {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) {
            return true
        }
        return activity.checkSelfPermission(audioPermission()) == PackageManager.PERMISSION_GRANTED
    }

    private fun requestAudioPermission() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) {
            return
        }
        try {
            activity.requestPermissions(arrayOf(audioPermission()), REQUEST_SCAN_AUDIO)
        } catch (_: Throwable) {
            pendingScan?.success(emptyList<Map<String, Any>>())
            pendingScan = null
        }
    }

    companion object {
        private const val REQUEST_PICK_AUDIO = 0x5354
        private const val REQUEST_SCAN_AUDIO = 0x5355
    }
}
