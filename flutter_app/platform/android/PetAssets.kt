package xyz.jsspace.jsspace_client

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.net.Uri
import android.provider.OpenableColumns
import io.flutter.plugin.common.MethodChannel
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.URI
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit

class PetAssets(private val activity: Activity) {
    private companion object {
        const val REQUEST = 0x5041
        const val MAX_BYTES = 20L * 1024 * 1024
        const val MAX_SELECTION = 64
        const val MAX_LIBRARY = 256L * 1024 * 1024
        val formats = mapOf(
            "image" to setOf("png", "jpg", "jpeg", "gif", "webp", "bmp", "ico"),
            "audio" to setOf("mp3", "wav", "ogg", "flac", "m4a", "aac")
        )
        val worker = ThreadPoolExecutor(1, 1, 30, TimeUnit.SECONDS, ArrayBlockingQueue<Runnable>(16))
            .apply { allowCoreThreadTimeOut(true) }
    }

    private data class Pick(val type: String, val multiple: Boolean, val result: MethodChannel.Result)

    private var pending: Pick? = null
    private var confirming = false
    private val root by lazy { File(activity.filesDir.canonicalFile, "pet-assets") }
    private val permissions by lazy { activity.getSharedPreferences("pet-assets-hosts", Activity.MODE_PRIVATE) }

    fun handle(method: String, p: JSONObject, result: MethodChannel.Result) {
        try {
            when (method) {
                "assets.pickImages", "asset.pickImages" -> pick(Pick("image", p.optBoolean("multiple", true), result))
                "assets.pickAudio", "asset.pickAudio" -> pick(Pick("audio", p.optBoolean("multiple", false), result))
                "assets.download", "asset.download" -> download(p, result)
                "assets.list", "asset.list" -> submit(result) { list(p.optString("type")) }
                "assets.remove", "asset.remove" -> submit(result) { remove(p.optString("name")) }
                "assets.dir", "asset.dir" -> submit(result) { mapOf("dir" to root.path) }
                else -> result.notImplemented()
            }
        } catch (e: Exception) {
            fail(result, e)
        }
    }

    private fun fail(result: MethodChannel.Result, e: Exception) {
        val message = when (e) {
            is RejectedExecutionException -> "素材请求过多，请稍后再试"
            is IllegalStateException -> e.message
            is IOException -> "素材读写或下载失败，请检查网络及可用空间"
            else -> "素材请求失败，请检查参数和访问权限"
        }
        result.error("asset_error", message, null)
    }

    private fun submit(result: MethodChannel.Result, action: () -> Map<String, Any>) {
        try {
            worker.execute {
                try {
                    directory(root)
                    formats.keys.forEach { directory(File(root, it)) }
                    val response = action()
                    activity.runOnUiThread { result.success(response) }
                } catch (e: Exception) {
                    activity.runOnUiThread { fail(result, e) }
                }
            }
        } catch (e: RejectedExecutionException) {
            fail(result, e)
        }
    }

    private fun directory(dir: File) {
        check((dir.isDirectory || dir.mkdir()) && dir.canonicalFile == dir) { "素材目录不可用" }
    }

    private fun files(type: String = ""): List<File> {
        check(type.isEmpty() || type in formats) { "素材类型必须是 image 或 audio" }
        return formats.keys.filter { type.isEmpty() || type == it }.flatMap { kind ->
            val entries = File(root, kind).listFiles() ?: error("无法读取素材目录")
            entries.filter { it.isFile && it.canonicalFile == it && it.extension.lowercase(Locale.ROOT) in formats.getValue(kind) }
        }
    }

    private fun info(file: File): Map<String, Any> = mapOf(
        "name" to file.name, "path" to file.path, "type" to file.parentFile!!.name, "size" to file.length()
    )

    private fun list(type: String): Map<String, Any> {
        val date = SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", Locale.ROOT).apply {
            timeZone = TimeZone.getTimeZone("UTC")
        }
        val items = files(type).sortedBy { it.name }.map {
            info(it) + ("modified" to date.format(Date(it.lastModified())))
        }
        return mapOf("files" to items, "dir" to root.path, "type" to type)
    }

    private fun remove(name: String): Map<String, Any> {
        val target = files().singleOrNull { it.name == name || it.path == name } ?: error("素材不存在或路径无效")
        check(target.delete()) { "删除素材失败" }
        return emptyMap()
    }

    private fun pick(request: Pick) {
        check(pending == null && !confirming) { "请先完成上一次素材选择或授权" }
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "${request.type}/*"
            putExtra(Intent.EXTRA_ALLOW_MULTIPLE, request.multiple)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        activity.startActivityForResult(intent, REQUEST)
        pending = request
    }

    fun onResult(request: Int, code: Int, data: Intent?): Boolean {
        if (request != REQUEST) return false
        val pick = pending ?: return false
        pending = null
        try {
            val uris = linkedSetOf<Uri>()
            if (code == Activity.RESULT_OK) {
                val clip = data?.clipData
                if (clip != null) {
                    check(clip.itemCount <= MAX_SELECTION) { "一次最多选择 $MAX_SELECTION 个素材" }
                    for (i in 0 until clip.itemCount) uris.add(clip.getItemAt(i).uri ?: error("无效的素材"))
                } else {
                    data?.data?.let { uris.add(it) }
                }
                check(pick.multiple || uris.size <= 1) { "只能选择一个素材" }
                check(uris.all { it.scheme == "content" }) { "仅允许系统选择的内容" }
            }
            submit(pick.result) {
                val imported = mutableListOf<File>()
                try {
                    val resolver = activity.contentResolver
                    var remaining = capacity()
                    for (uri in uris) {
                        val name = resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                            if (it.moveToFirst()) it.getString(0) else null
                        } ?: "asset"
                        val target = target(name, pick.type, "")
                        val input = resolver.openInputStream(uri) ?: error("无法打开所选素材")
                        val file = input.use { save(it, target, remaining) }
                        imported.add(file)
                        remaining -= file.length()
                    }
                    mapOf("files" to imported.map(::info), "path" to imported.firstOrNull()?.path.orEmpty(), "dir" to root.path)
                } catch (e: Exception) {
                    imported.forEach { it.delete() }
                    throw e
                }
            }
        } catch (e: Exception) {
            fail(pick.result, e)
        }
        return true
    }

    private fun download(p: JSONObject, result: MethodChannel.Result) {
        val uri = URI(p.optString("url"))
        val host = uri.host?.lowercase(Locale.ROOT).orEmpty()
        check(uri.scheme?.lowercase(Locale.ROOT) in setOf("http", "https") && host.isNotEmpty() &&
            uri.rawUserInfo == null && uri.port in -1..65535 && uri.port != 0) { "无效的 HTTP(S) 下载地址" }
        val url = uri.toURL()
        check(url.host.equals(host, true)) { "下载域名不一致" }
        val remote = uri.path.orEmpty().substringAfterLast('/')
        val name = p.optString("name").ifBlank { remote.ifBlank { "asset" } }
        val type = p.optString("type")
        val destination = target(name, type, remote.substringAfterLast('.', ""))
        fun start() = submit(result) {
            val cached = destination.isFile && destination.canonicalFile == destination && destination.length() in 1L..MAX_BYTES
            val file = if (cached) destination else {
                check(InetAddress.getAllByName(host).all { address ->
                    !address.isAnyLocalAddress && !address.isLoopbackAddress && !address.isLinkLocalAddress &&
                        !address.isSiteLocalAddress && !address.isMulticastAddress &&
                        !(address.address.size == 16 && (address.address[0].toInt() and 254) == 252)
                }) { "不允许从本地或内网地址下载素材" }
                val connection = url.openConnection() as HttpURLConnection
                try {
                    connection.instanceFollowRedirects = false
                    connection.connectTimeout = 10000
                    connection.readTimeout = 15000
                    connection.useCaches = false
                    connection.setRequestProperty("Accept-Encoding", "identity")
                    check(connection.responseCode == 200) { "下载失败，不接受重定向或非 200 响应" }
                    val length = connection.getHeaderField("Content-Length")?.toLongOrNull()
                    check(length == null || length in 1L..MAX_BYTES) { "素材为空或超过 20 MiB" }
                    connection.inputStream.use { save(it, destination, capacity(), length) }
                } finally {
                    connection.disconnect()
                }
            }
            info(file) + mapOf("host" to host, "cached" to cached)
        }
        if (permissions.getBoolean(host, false)) return start()
        check(!confirming && pending == null && !activity.isFinishing && !activity.isDestroyed) { "当前无法确认下载" }
        fun deny() = result.error("asset_denied", "用户拒绝了该站点的下载", null)
        AlertDialog.Builder(activity)
            .setTitle("允许下载素材？")
            .setMessage("网页请求从以下站点下载图片或音频：\n\n$host\n\n允许后将记住此域名，不再询问。")
            .setPositiveButton("允许") { _, _ ->
                permissions.edit().putBoolean(host, true).apply()
                start()
            }
            .setNegativeButton("拒绝") { _, _ -> deny() }
            .setOnCancelListener { deny() }
            .setOnDismissListener { confirming = false }
            .show()
        confirming = true
    }

    private fun target(name: String, type: String, fallback: String): File {
        check(name.isNotBlank() && !name.startsWith('.') && !name.endsWith('.') && name.toByteArray().size <= 200 &&
            name.none { it == '/' || it == '\\' || it == ':' || it.isISOControl() }) { "无效的素材名称" }
        val ext = name.substringAfterLast('.', "").ifEmpty { fallback }.lowercase(Locale.ROOT)
        val kind = if (type.isEmpty()) formats.keys.firstOrNull { ext in formats.getValue(it) } else type
        check(kind != null && kind in formats && (ext.isEmpty() || ext in formats.getValue(kind))) { "不支持的素材格式或类型不匹配" }
        val base = name.substringBeforeLast('.')
        return File(File(root, kind), if (ext.isEmpty()) base else "$base.$ext")
    }

    private fun capacity() = MAX_LIBRARY - files().sumOf { it.length() }

    private fun save(input: InputStream, target: File, remaining: Long, expected: Long? = null): File {
        val dir = target.parentFile!!
        val temp = File.createTempFile(".asset-", ".part", dir)
        try {
            var size = 0L
            val buffer = ByteArray(32768)
            temp.outputStream().use { out ->
                while (true) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    size += n
                    check(size <= MAX_BYTES) { "单个素材不能超过 20 MiB" }
                    check(size <= remaining) { "素材库容量已达 256 MiB，请先删除部分素材" }
                    out.write(buffer, 0, n)
                }
            }
            check(size > 0 && (expected == null || expected == size)) { "素材为空或下载不完整" }
            val detected = detect(temp)
            val ext = target.extension.ifEmpty { detected }
            check(ext in formats.getValue(dir.name) && (ext == detected || (ext == "jpeg" && detected == "jpg"))) {
                "素材内容与格式不匹配"
            }
            val base = target.nameWithoutExtension
            var file = File(dir, "$base.$ext")
            var index = 1
            while (file.exists()) file = File(dir, "$base-${index++}.$ext")
            check(file.canonicalFile == file && temp.renameTo(file)) { "保存素材失败" }
            return file
        } finally {
            temp.delete()
        }
    }

    private fun detect(file: File): String {
        val bytes = ByteArray(16)
        val n = file.inputStream().use { it.read(bytes) }
        check(n >= 4) { "素材内容过短" }
        val header = String(bytes, 0, n, Charsets.ISO_8859_1)
        val first = bytes[0].toInt() and 255
        val second = bytes[1].toInt() and 255
        return when {
            header.startsWith("\u0089PNG\r\n\u001a\n") -> "png"
            header.startsWith("\u00ff\u00d8\u00ff") -> "jpg"
            header.startsWith("GIF87a") || header.startsWith("GIF89a") -> "gif"
            header.startsWith("RIFF") && header.startsWith("WEBP", 8) -> "webp"
            header.startsWith("BM") -> "bmp"
            header.startsWith("\u0000\u0000\u0001\u0000") -> "ico"
            header.startsWith("RIFF") && header.startsWith("WAVE", 8) -> "wav"
            header.startsWith("OggS") -> "ogg"
            header.startsWith("fLaC") -> "flac"
            header.startsWith("ftyp", 4) -> "m4a"
            header.startsWith("ADIF") || (first == 255 && (second and 246) == 240) -> "aac"
            header.startsWith("ID3") || (first == 255 && (second and 224) == 224) -> "mp3"
            else -> error("无法识别素材内容")
        }
    }
}
