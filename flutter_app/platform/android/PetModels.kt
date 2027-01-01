package xyz.jsspace.jsspace_client

import android.app.Activity
import android.content.Intent
import android.graphics.BitmapFactory
import android.net.Uri
import android.util.JsonReader
import android.util.JsonToken
import io.flutter.plugin.common.MethodChannel
import org.json.JSONObject
import java.io.File
import java.io.RandomAccessFile
import java.util.Locale
import java.util.UUID
import java.util.concurrent.Executors
import java.util.zip.ZipInputStream

class PetModels(private val activity: Activity) {
    private companion object {
        const val REQUEST = 0x504D
        const val MB = 1024L * 1024
        const val MODEL = "model.model3.json"
        val worker = Executors.newSingleThreadExecutor()
        val unsafe = Regex("[\\p{Cntrl}\\\\:%?#]")
    }

    private var pending: MethodChannel.Result? = null
    private var importing = false

    fun pick(result: MethodChannel.Result) {
        if (pending != null || importing) {
            result.error("model_busy", "正在选择或导入模型", null)
            return
        }
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "application/zip"
            putExtra(Intent.EXTRA_MIME_TYPES, arrayOf("application/zip", "application/x-zip-compressed"))
        }
        pending = result
        try {
            activity.startActivityForResult(intent, REQUEST)
        } catch (e: Exception) {
            pending = null
            result.error("model_error", "无法打开文件选择器", null)
        }
    }

    fun onResult(request: Int, code: Int, data: Intent?): Boolean {
        if (request != REQUEST) return false
        val result = pending ?: return false
        pending = null
        if (code != Activity.RESULT_OK) {
            result.success(null)
            return true
        }
        val uri = data?.data
        if (uri == null || uri.scheme != "content") {
            result.error("model_error", "请选择本地 ZIP 文件", null)
            return true
        }
        importing = true
        worker.execute {
            try {
                val response = install(uri)
                activity.runOnUiThread {
                    importing = false
                    result.success(response)
                }
            } catch (e: Exception) {
                val message = (e as? IllegalStateException)?.message ?: "模型包无效或无法读写文件"
                activity.runOnUiThread {
                    importing = false
                    result.error("model_error", message, null)
                }
            }
        }
        return true
    }

    private fun install(uri: Uri): Map<String, String> {
        val files = activity.filesDir.canonicalFile
        val root = File(files, "live2d")
        check((root.isDirectory || root.mkdir()) && root.canonicalFile == root) { "模型目录不可用" }
        val work = File(files, ".model-${UUID.randomUUID()}")
        check(work.mkdir()) { "无法创建临时目录" }
        try {
            val archive = File(work, "source.zip")
            val buffer = ByteArray(32768)
            activity.contentResolver.openInputStream(uri)?.use { input ->
                archive.outputStream().use { out ->
                    var size = 0L
                    while (true) {
                        val n = input.read(buffer)
                        if (n < 0) break
                        size += n
                        check(size <= 64 * MB) { "ZIP 不能超过 64 MB" }
                        out.write(buffer, 0, n)
                    }
                }
            } ?: error("无法打开模型包")
            val source = extract(archive, File(work, "raw"), buffer)
            val ready = File(work, "ready")
            check(ready.mkdir()) { "无法创建模型目录" }
            prepare(source, ready)
            val stem = source.name.dropLast(".model3.json".length)
            val label = if (stem.equals("model", true) && source.parentFile?.name != "raw") source.parentFile!!.name else stem
            val base = label.replace(Regex("[^A-Za-z0-9_-]+"), "_").trim('_', '-').take(40).ifEmpty { "model" }
            val name = if (base == "Haru" || File(root, base).exists()) "${base}_${UUID.randomUUID()}" else base
            val target = File(root, name)
            check(!target.exists() && ready.renameTo(target)) { "无法保存模型" }
            return mapOf("name" to name, "dir" to name, "model" to name)
        } finally {
            work.deleteRecursively()
        }
    }

    private fun relative(path: String): String {
        val parts = path.split('/')
        check(path.length <= 512 && parts.size <= 16 && !unsafe.containsMatchIn(path) &&
            parts.all { it.isNotBlank() && it != "." && it != ".." && it.toByteArray().size <= 255 }) {
            "模型包包含不安全的路径"
        }
        return path
    }

    private fun extract(archive: File, raw: File, buffer: ByteArray): File {
        var model: File? = null
        var total = 0L
        val seen = HashSet<String>()
        ZipInputStream(archive.inputStream().buffered()).use { zip ->
            while (true) {
                val entry = zip.nextEntry ?: break
                val path = relative(entry.name.removeSuffix("/"))
                check(seen.size < 512 && seen.add(path.lowercase(Locale.ROOT))) { "ZIP 条目过多或路径重复" }
                if (entry.isDirectory) {
                    check(zip.read() == -1) { "ZIP 目录异常" }
                    continue
                }
                val file = File(raw, path)
                val parent = file.parentFile ?: error("无效路径")
                check(file.canonicalFile == file && (parent.isDirectory || parent.mkdirs()) && file.createNewFile()) { "ZIP 路径冲突" }
                file.outputStream().use { out ->
                    var size = 0L
                    while (true) {
                        val n = zip.read(buffer)
                        if (n < 0) break
                        size += n
                        total += n
                        check(size <= 32 * MB && total <= 128 * MB) { "模型解压大小超限" }
                        out.write(buffer, 0, n)
                    }
                }
                if (file.name.endsWith(".model3.json", true) && !file.name.startsWith("._") && "__MACOSX" !in path.split('/')) {
                    check(model == null) { "每个 ZIP 只能包含一个模型" }
                    model = file
                }
            }
        }
        return model ?: error("未找到 model3.json")
    }

    private fun prepare(source: File, ready: File) {
        val root = source.parentFile ?: error("缺少模型目录")
        check(source.length() in 1..MB) { "模型配置大小异常" }
        val text = source.readBytes().decodeToString(throwOnInvalidSequence = true).removePrefix("\uFEFF")
        JsonReader(text.reader()).use {
            validateJson(it, 0)
            check(it.peek() == JsonToken.END_DOCUMENT) { "模型配置格式异常" }
        }
        val model = JSONObject(text)
        check(model.get("Version") == 3) { "仅支持 model3 格式" }
        val refs = model.getJSONObject("FileReferences")
        val resources = linkedMapOf<String, File>()
        var pixels = 0L
        fun add(value: Any?, vararg suffixes: String) {
            check(value is String && suffixes.any { value.endsWith(it, true) }) { "模型资源类型错误" }
            val path = relative(value.removePrefix("./"))
            val file = File(root, path)
            check(file != source && file.isFile && file.canonicalFile == file && file.length() > 0) { "模型引用缺失或无效" }
            if (path in resources) return
            when (file.extension.lowercase(Locale.ROOT)) {
                "moc3" -> validateMoc(file)
                "png" -> {
                    pixels += validatePng(file)
                    check(pixels <= 32 * MB) { "纹理总像素超限" }
                }
                "json" -> check(file.length() <= 8 * MB) { "模型附属配置过大" }
            }
            resources[path] = file
        }
        add(refs.get("Moc"), ".moc3")
        val textures = refs.getJSONArray("Textures")
        check(textures.length() in 1..16) { "纹理数量异常" }
        for (i in 0 until textures.length()) add(textures.get(i), ".png")
        for (key in refs.keys()) {
            when (key) {
                "Moc", "Textures" -> Unit
                "Physics" -> add(refs.get(key), ".physics3.json")
                "Pose" -> add(refs.get(key), ".pose3.json")
                "DisplayInfo" -> add(refs.get(key), ".cdi3.json")
                "UserData" -> add(refs.get(key), ".userdata3.json")
                "Expressions" -> {
                    val expressions = refs.getJSONArray(key)
                    for (i in 0 until expressions.length()) add(expressions.getJSONObject(i).get("File"), ".exp3.json")
                }
                "Motions" -> {
                    val groups = refs.getJSONObject(key)
                    for (group in groups.keys()) {
                        val motions = groups.getJSONArray(group)
                        for (i in 0 until motions.length()) {
                            val motion = motions.getJSONObject(i)
                            add(motion.get("File"), ".motion3.json")
                            if (motion.has("Sound")) add(motion.get("Sound"), ".wav", ".mp3", ".ogg", ".m4a")
                        }
                    }
                }
                else -> error("不支持的模型资源引用")
            }
        }
        File(ready, MODEL).writeText(text)
        for ((path, file) in resources) {
            val dest = File(ready, path)
            dest.parentFile?.mkdirs()
            check(!dest.exists() && file.renameTo(dest)) { "模型资源保存失败" }
        }
    }

    private fun validateJson(reader: JsonReader, depth: Int) {
        check(depth <= 32) { "模型配置嵌套过深" }
        when (reader.peek()) {
            JsonToken.BEGIN_OBJECT -> {
                reader.beginObject()
                val keys = HashSet<String>()
                while (reader.hasNext()) {
                    check(keys.add(reader.nextName())) { "模型配置字段重复" }
                    validateJson(reader, depth + 1)
                }
                reader.endObject()
            }
            JsonToken.BEGIN_ARRAY -> {
                reader.beginArray()
                while (reader.hasNext()) validateJson(reader, depth + 1)
                reader.endArray()
            }
            else -> reader.skipValue()
        }
    }

    private fun validateMoc(file: File) {
        RandomAccessFile(file, "r").use {
            check(it.length() >= 128 && it.readInt() == 0x4D4F4333 && it.readUnsignedByte() in 1..6 &&
                it.readUnsignedByte() in 0..1) { "无效的 MOC3 文件头" }
        }
    }

    private fun validatePng(file: File): Long {
        RandomAccessFile(file, "r").use {
            check(it.length() >= 57 && it.readLong() == 0x89504E470D0A1A0AUL.toLong() &&
                it.readInt() == 13 && it.readInt() == 0x49484452) { "无效的 PNG 文件头" }
            it.seek(it.length() - 12)
            check(it.readInt() == 0 && it.readInt() == 0x49454E44 && it.readInt() == 0xAE426082.toInt()) { "PNG 文件不完整" }
        }
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(file.path, bounds)
        check(bounds.outMimeType == "image/png" && bounds.outWidth in 1..4096 && bounds.outHeight in 1..4096) { "纹理无效或超过 4096 像素" }
        return bounds.outWidth.toLong() * bounds.outHeight
    }
}
