package xyz.jsspace.jsspace_client

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Color
import android.os.Handler
import android.os.Looper
import android.view.ViewGroup
import android.webkit.JavascriptInterface
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import io.flutter.plugin.common.MethodChannel
import org.json.JSONObject
import java.io.File

@SuppressLint("SetJavaScriptEnabled")
class PetLive2D(context: Context, val name: String, private val close: () -> Unit) {
    companion object {
        private const val HOST = "pet.jsspace.invalid"
        private val valid = Regex("[A-Za-z0-9_-]{1,80}")
        private val scripts = setOf("index.html", "renderer.js", "pixi.min.js", "cubism4.min.js", "Core/live2dcubismcore.min.js")

        fun capabilities(ctx: Context): Map<String, Any> {
            val available = runCatching {
                (scripts + "model/model.model3.json").all { ctx.assets.open("live2d/$it").use { true } }
            }.getOrDefault(false)
            val names = File(ctx.filesDir, "live2d").listFiles().orEmpty().filter {
                valid.matches(it.name) && File(it, "model.model3.json").isFile
            }.map { it.name }.sorted()
            return mapOf("available" to available, "models" to if (available) listOf("Haru") + names else emptyList<String>())
        }

        fun validate(ctx: Context, name: String) {
            require(valid.matches(name)) { "模型名无效" }
            if (name == "Haru") ctx.assets.open("live2d/model/model.model3.json").close()
            else require(File(ctx.filesDir, "live2d/$name/model.model3.json").isFile) { "模型尚未导入" }
        }

        fun remove(ctx: Context, name: String) {
            require(name != "Haru") { "不能删除内置模型" }
            validate(ctx, name)
            check(File(ctx.filesDir, "live2d/$name").deleteRecursively()) { "删除失败" }
        }
    }

    private val main = Handler(Looper.getMainLooper())
    private var ready: ((String?) -> Unit)? = null
    private var metadata = emptyMap<String, Any>()
    private var disposed = false
    private var visible = true
    private var seq = 0
    private val pending = mutableMapOf<Int, MethodChannel.Result>()
    val loaded get() = metadata.isNotEmpty()
    private val timeout = Runnable { finish("Live2D 加载超时，请检查系统 WebView 和模型资源") }
    private val folder = File(context.filesDir.canonicalFile, "live2d/$name")

    private fun resource(ctx: Context, request: WebResourceRequest): WebResourceResponse {
        val uri = request.url
        val path = uri.path.orEmpty().removePrefix("/")
        val error = WebResourceResponse("text/plain", "utf-8", 404, "Not Found", emptyMap(), null)
        if (uri.scheme != "https" || uri.authority != HOST || request.method != "GET") return error
        return try {
            val type = when (path.substringAfterLast('.').lowercase()) {
                "html" -> "text/html"
                "js" -> "application/javascript"
                "json" -> "application/json"
                "png" -> "image/png"
                "moc3" -> "application/octet-stream"
                else -> return error
            }
            val stream = when {
                path in scripts -> ctx.assets.open("live2d/$path")
                !path.startsWith("model/") || path.contains("..") || type in listOf("text/html", "application/javascript") -> return error
                name == "Haru" -> ctx.assets.open("live2d/$path")
                else -> {
                    val file = File(folder, path.removePrefix("model/"))
                    if (file.canonicalFile != file || !file.isFile) return error
                    file.inputStream()
                }
            }
            WebResourceResponse(type, null, 200, "OK", mapOf("Cache-Control" to "no-store", "X-Content-Type-Options" to "nosniff"), stream)
        } catch (_: Exception) { error }
    }

    private inner class Bridge {
        @JavascriptInterface fun ready(json: String) {
            main.post {
                if (disposed || ready == null) return@post
                try {
                    val data = JSONObject(json)
                    fun list(key: String) = data.getJSONArray(key).let { a -> List(a.length()) { a.getString(it) } }
                    metadata = mapOf("loaded" to true, "model" to name, "path" to name,
                        "motions" to list("motions"), "expressions" to list("expressions"),
                        "canvasWidth" to data.optInt("canvasWidth"), "canvasHeight" to data.optInt("canvasHeight"))
                } catch (_: Exception) {
                    finish("模型信息无效")
                    return@post
                }
                if (!visible) view.evaluateJavascript("petVisible(false)", null)
                finish(null)
            }
        }
        @JavascriptInterface fun failed(message: String) {
            main.post { if (!disposed) { if (loaded) close() else finish(message.take(200)) } }
        }
        @JavascriptInterface fun reply(id: Int, error: String) {
            main.post {
                val result = pending.remove(id) ?: return@post
                if (error.isEmpty()) result.success(emptyMap<String, Any>()) else result.error("live2d", error, null)
            }
        }
    }

    private val ctx = context.applicationContext
    val view = WebView(context).apply {
        setBackgroundColor(Color.TRANSPARENT)
        settings.javaScriptEnabled = true
        settings.allowFileAccess = false
        settings.allowContentAccess = false
        settings.cacheMode = android.webkit.WebSettings.LOAD_NO_CACHE
        webViewClient = object : WebViewClient() {
            @Suppress("OVERRIDE_DEPRECATION")
            override fun shouldOverrideUrlLoading(view: WebView, url: String) = true
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest) = true
            override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest) = resource(ctx, request)
        }
        addJavascriptInterface(Bridge(), "PetLive")
    }

    fun start(callback: (String?) -> Unit) {
        ready = callback
        main.postDelayed(timeout, 20000)
        try { view.loadUrl("https://$HOST/index.html") } catch (e: Exception) { finish(e.message ?: "加载失败") }
    }

    private fun finish(error: String?) {
        main.removeCallbacks(timeout)
        val callback = ready
        ready = null
        callback?.invoke(error)
    }

    fun info() = metadata

    fun command(method: String, p: JSONObject, result: MethodChannel.Result) {
        check(loaded && !disposed && pending.size < 32) { "模型未就绪或请求过多" }
        val id = ++seq
        pending[id] = result
        main.postDelayed({ pending.remove(id)?.error("live2d", "模型操作超时", null) }, 10000)
        view.evaluateJavascript("petCommand(${JSONObject.quote(method)},JSON.parse(${JSONObject.quote(p.toString())})).then(()=>PetLive.reply($id,''),e=>PetLive.reply($id,String(e)))", null)
    }

    fun setVisible(show: Boolean) {
        if (visible == show) return
        visible = show
        if (loaded) view.evaluateJavascript("petVisible($show)", null)
    }

    fun dispose() {
        if (disposed) return
        disposed = true
        finish("桌宠已关闭")
        main.removeCallbacksAndMessages(null)
        pending.values.forEach { it.error("closed", "桌宠已关闭", null) }
        pending.clear()
        (view.parent as? ViewGroup)?.removeView(view)
        view.removeJavascriptInterface("PetLive")
        view.destroy()
    }
}
