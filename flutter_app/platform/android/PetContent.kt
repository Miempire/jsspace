@file:Suppress("DEPRECATION", "OVERRIDE_DEPRECATION")

package xyz.jsspace.jsspace_client

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ImageDecoder
import android.graphics.Movie
import android.graphics.drawable.AnimatedImageDrawable
import android.graphics.drawable.Drawable
import android.media.MediaPlayer
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.Base64
import android.util.LruCache
import android.webkit.JavascriptInterface
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.FrameLayout
import android.widget.ImageView
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.io.File
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit

class PetContent(context: Context, val mode: String, private val self: (String, JSONObject) -> Unit) : FrameLayout(context) {
    private companion object {
        const val MiB = 1024 * 1024
        const val MAX_SIDE = 1024
        val images = setOf("png", "jpg", "jpeg", "gif", "webp", "bmp", "ico")
        val audio = setOf("mp3", "wav", "ogg", "flac", "m4a", "aac")
        val prefix = """
            <!doctype html><meta charset="utf-8">
            <meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; font-src data:; connect-src 'none'; frame-src 'none'; base-uri 'none'; form-action 'none'">
            <meta name="viewport" content="width=device-width,initial-scale=1">
            <meta http-equiv="x-dns-prefetch-control" content="off">
            <style>html,body{margin:0;height:100%;overflow:hidden}</style>
            <script>
            for(const key of ['RTCPeerConnection','webkitRTCPeerConnection']) Object.defineProperty(window,key,{value:undefined,configurable:false});
            window.jsSpace={window:{
              close:async function(){PetSelf.close()},
              moveBy:async function(id,dx,dy){
                if(typeof id==='object' && id){dx=id.dx;dy=id.dy}
                else if(arguments.length===2){dy=dx;dx=id}
                PetSelf.moveBy(Number(dx)||0,Number(dy)||0)
              }
            }};
            </script>
        """.trimIndent()
    }

    private data class Clip(val paths: List<String>, val fps: Int, val loop: Boolean)
    private data class Decoded(val bitmap: Bitmap? = null, val drawable: Drawable? = null, val movie: Movie? = null)

    private val main = Handler(Looper.getMainLooper())
    private val worker = ThreadPoolExecutor(1, 1, 10, TimeUnit.SECONDS, ArrayBlockingQueue(1)).apply {
        allowCoreThreadTimeOut(true)
    }
    private val cache = object : LruCache<String, Bitmap>(8 * MiB) {
        override fun sizeOf(key: String, value: Bitmap) = value.allocationByteCount
    }
    private val clips = mutableMapOf<String, Clip>()
    private var current: Clip? = null
    private var generation = 0L
    private var disposed = false
    private var player: MediaPlayer? = null
    private var browser: WebView? = null
    private var sprite: Sprite? = null
    private var next: Runnable? = null

    init {
        check(Looper.myLooper() == Looper.getMainLooper())
        if (mode == "sprite") {
            sprite = Sprite(context).also { addView(it, LayoutParams(-1, -1)) }
        } else if (mode == "html") {
            browser = offlineView().also { addView(it, LayoutParams(-1, -1)) }
        }
    }

    private fun onMain(action: () -> Unit) {
        if (Looper.myLooper() == main.looper) {
            if (!disposed) action()
        } else {
            main.post { if (!disposed) action() }
        }
    }

    private inner class Bridge {
        @JavascriptInterface
        fun close() = onMain { self("window.close", JSONObject()) }

        @JavascriptInterface
        fun moveBy(dx: Double, dy: Double) {
            if (!dx.isFinite() || !dy.isFinite()) return
            val x = dx.toInt().coerceIn(-10000, 10000)
            val y = dy.toInt().coerceIn(-10000, 10000)
            onMain { self("window.moveBy", JSONObject().put("dx", x).put("dy", y)) }
        }
    }

    @SuppressLint("SetJavaScriptEnabled")
    private fun offlineView() = WebView(context).apply {
        setBackgroundColor(Color.TRANSPARENT)
        settings.apply {
            allowFileAccess = false
            allowContentAccess = false
            allowFileAccessFromFileURLs = false
            allowUniversalAccessFromFileURLs = false
            blockNetworkLoads = true
            cacheMode = WebSettings.LOAD_NO_CACHE
            domStorageEnabled = false
            setGeolocationEnabled(false)
            javaScriptCanOpenWindowsAutomatically = false
            javaScriptEnabled = true
        }
        webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView, url: String) = true
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest) = true
            override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse? {
                if (request.url.scheme == "data") return null
                return WebResourceResponse("text/plain", "utf-8", ByteArrayInputStream(ByteArray(0)))
            }
        }
        addJavascriptInterface(Bridge(), "PetSelf")
    }

    fun update(p: JSONObject) = onMain {
        if (mode == "sprite") {
            if (p.has("frames") || p.has("image")) {
                clip(p)?.let { play(it) }
            } else if (p.has("fps") || p.has("loop")) {
                current?.let { play(it.copy(fps = p.optInt("fps", it.fps).coerceIn(1, 60), loop = p.optBoolean("loop", it.loop))) }
            }
        } else {
            val html = p.opt("html") as? String ?: return@onMain
            if (html.length > MiB) return@onMain
            val data = Base64.encodeToString((prefix + html).toByteArray(), Base64.NO_WRAP)
            browser?.loadData(data, "text/html", "base64")
        }
    }

    fun command(method: String, p: JSONObject) = onMain {
        when (method) {
            "pet.sound" -> sound(p)
            "pet.stopSound" -> stopSound()
            "pet.play" -> if (sprite != null) clip(p)?.let { play(it) }
            "pet.defineAnimation" -> {
                val name = p.optString("name")
                if (sprite != null && name.length in 1..128 && (name in clips || clips.size < 32)) {
                    clip(p)?.let { clips[name] = it }
                }
            }
            "pet.animate" -> clips[p.optString("name")]?.let { play(it) }
        }
    }

    private fun clip(p: JSONObject): Clip? {
        val frames = p.optJSONArray("frames")
        val count = frames?.length() ?: 0
        if (count > 128) return null
        val paths = if (count == 0) listOf(p.optString("image")) else List(count) { frames!!.optString(it) }
        if (paths.any { it.length !in 1..512 }) return null
        return Clip(paths, p.optInt("fps", 8).coerceIn(1, 60), p.optBoolean("loop", true))
    }

    private fun asset(type: String, path: String): File? {
        if (path.length !in 1..512 || '\u0000' in path || '\\' in path) return null
        val dir = File(context.filesDir.canonicalFile, "pet-assets/$type")
        val file = File(dir, File(path).name)
        if (path != file.name && path != file.path) return null
        val formats = if (type == "image") images else audio
        if (file.extension.lowercase() !in formats || file.canonicalFile != file || !file.isFile) return null
        return file.takeIf { it.length() in 1L..20L * MiB }
    }

    private fun decode(path: String, single: Boolean): Decoded? {
        val file = asset("image", path) ?: return null
        val options = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(file.path, options)
        val w = options.outWidth
        val h = options.outHeight
        if (w !in 1..8192 || h !in 1..8192 || w * h > 16 * MiB) return null
        if (single && options.outMimeType == "image/gif") {
            if (maxOf(w, h) > MAX_SIDE || file.length() > 6 * MiB) return null
            if (Build.VERSION.SDK_INT >= 28) {
                return Decoded(drawable = ImageDecoder.decodeDrawable(ImageDecoder.createSource(file)))
            }
            return Movie.decodeFile(file.path)?.let { Decoded(movie = it) }
        }
        options.inJustDecodeBounds = false
        options.inSampleSize = 1
        while (maxOf(w, h) > MAX_SIDE * options.inSampleSize) options.inSampleSize *= 2
        return BitmapFactory.decodeFile(file.path, options)?.let { Decoded(bitmap = it) }
    }

    private fun cancelFrames() {
        generation++
        next?.let { main.removeCallbacks(it) }
        next = null
        worker.queue.clear()
        sprite?.clear()
        cache.evictAll()
        current = null
    }

    private fun play(clip: Clip) {
        cancelFrames()
        current = clip
        frame(clip, 0, generation)
    }

    private fun frame(clip: Clip, index: Int, token: Long) {
        val path = clip.paths[index]
        val deadline = SystemClock.uptimeMillis() + 1000L / clip.fps
        fun show(decoded: Decoded?) {
            if (disposed || generation != token || decoded == null) return
            decoded.bitmap?.let { cache.put(path, it) }
            sprite?.show(decoded, clip.loop)
            if (clip.paths.size == 1 || (!clip.loop && index == clip.paths.lastIndex)) return
            next = Runnable { frame(clip, (index + 1) % clip.paths.size, token) }.also {
                main.postAtTime(it, deadline)
            }
        }
        val cached = cache.get(path)
        if (cached != null) {
            show(Decoded(bitmap = cached))
            return
        }
        worker.execute {
            val result = try {
                decode(path, clip.paths.size == 1)
            } catch (_: Exception) {
                null
            } catch (_: OutOfMemoryError) {
                null
            }
            main.post { show(result) }
        }
    }

    private class Sprite(context: Context) : ImageView(context) {
        private var movie: Movie? = null
        private var start = 0L
        private var repeat = false

        fun clear() {
            if (Build.VERSION.SDK_INT >= 28) (drawable as? AnimatedImageDrawable)?.stop()
            movie = null
            setImageDrawable(null)
            invalidate()
        }

        fun show(frame: Decoded, loop: Boolean) {
            if (frame.bitmap != null) {
                setImageBitmap(frame.bitmap)
            } else if (frame.movie != null) {
                setLayerType(LAYER_TYPE_SOFTWARE, null)
                movie = frame.movie
                start = SystemClock.uptimeMillis()
                repeat = loop
                invalidate()
            } else {
                setImageDrawable(frame.drawable)
                if (Build.VERSION.SDK_INT >= 28) (frame.drawable as? AnimatedImageDrawable)?.apply {
                    repeatCount = if (loop) AnimatedImageDrawable.REPEAT_INFINITE else 0
                    start()
                }
            }
        }

        override fun onDraw(canvas: Canvas) {
            val gif = movie ?: return super.onDraw(canvas)
            val duration = gif.duration().coerceAtLeast(1)
            val elapsed = SystemClock.uptimeMillis() - start
            gif.setTime(if (repeat) (elapsed % duration).toInt() else minOf(elapsed, duration - 1L).toInt())
            val scale = minOf(width.toFloat() / gif.width(), height.toFloat() / gif.height())
            canvas.save()
            canvas.translate((width - gif.width() * scale) / 2, (height - gif.height() * scale) / 2)
            canvas.scale(scale, scale)
            gif.draw(canvas, 0f, 0f)
            canvas.restore()
            if (duration > 1 && (repeat || elapsed < duration)) postInvalidateOnAnimation()
        }
    }

    private fun sound(p: JSONObject) {
        val path = p.optString("name").ifEmpty { p.optString("url") }
        val raw = p.optDouble("volume", 0.8).takeIf { it.isFinite() } ?: 0.8
        val volume = (if (raw > 1) raw / 100 else raw).coerceIn(0.0, 1.0).toFloat()
        try {
            val file = asset("audio", path) ?: return
            stopSound()
            val sound = MediaPlayer()
            player = sound
            sound.setOnCompletionListener { if (player === it) stopSound() }
            sound.setOnErrorListener { failed, _, _ ->
                if (player === failed) stopSound()
                true
            }
            sound.setOnPreparedListener { ready ->
                if (player === ready) {
                    try {
                        ready.start()
                    } catch (_: IllegalStateException) {
                        stopSound()
                    }
                }
            }
            file.inputStream().use { sound.setDataSource(it.fd) }
            sound.isLooping = p.optBoolean("loop", false)
            sound.setVolume(volume, volume)
            sound.prepareAsync()
        } catch (_: Exception) {
            stopSound()
        }
    }

    private fun stopSound() {
        val previous = player
        player = null
        previous?.release()
    }

    fun dispose() = onMain {
        disposed = true
        cancelFrames()
        worker.shutdownNow()
        clips.clear()
        stopSound()
        removeAllViews()
        sprite = null
        browser?.apply {
            removeJavascriptInterface("PetSelf")
            stopLoading()
            destroy()
        }
        browser = null
    }
}
