@file:Suppress("DEPRECATION")

package xyz.jsspace.jsspace_client

import android.animation.ValueAnimator
import android.content.Context
import android.graphics.Color
import android.graphics.PixelFormat
import android.graphics.Rect
import android.graphics.drawable.GradientDrawable
import android.hardware.input.InputManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import android.view.WindowInsets
import android.view.WindowManager
import android.view.WindowManager.LayoutParams
import android.view.animation.AccelerateDecelerateInterpolator
import android.view.animation.AccelerateInterpolator
import android.view.animation.BounceInterpolator
import android.view.animation.DecelerateInterpolator
import android.view.animation.LinearInterpolator
import android.webkit.WebView
import android.widget.FrameLayout
import android.widget.TextView
import org.json.JSONObject
import kotlin.math.PI
import kotlin.math.hypot
import kotlin.math.roundToInt
import kotlin.math.sin

class PetOverlay(
    private val context: Context,
    val id: String,
    p: JSONObject,
    private val emit: (Map<String, Any>) -> Unit,
    private val close: () -> Unit
) {
    private val wm = context.getSystemService(WindowManager::class.java)!!
    private val main = Handler(Looper.getMainLooper())
    private val content = PetContent(context, p.optString("mode", "html"), ::command)
    val live = if (content.mode == "live2d") PetLive2D(context, p.getString("model"), close) else null
    private val defaultSize = if (content.mode == "sprite") 200 else 280
    private var requestedWidth = p.optInt("width", defaultSize)
    private var requestedHeight = p.optInt("height", defaultSize)
    private var visible = p.optBoolean("visible", true)
    private var through = p.optBoolean("clickThrough", false)
    private var draggable = p.optBoolean("draggable", true)
    private var hitbox = p.optJSONObject("hitbox")
    private var opacity = 1f
    private var attached = false
    private var disposed = false
    private val screen = Rect()
    private val passAlpha = if (Build.VERSION.SDK_INT >= 31) {
        context.getSystemService(InputManager::class.java)?.maximumObscuringOpacityForTouch ?: 0.8f
    } else 1f
    private val window = params().apply {
        x = p.optInt("x", Int.MAX_VALUE)
        y = p.optInt("y", Int.MAX_VALUE)
    }
    private val root = object : FrameLayout(context) {
        override fun dispatchTouchEvent(event: MotionEvent): Boolean {
            if (through || disposed) return false
            val wasDragging = dragging
            if (!touch(event)) return false
            if (dragging && !wasDragging) {
                val cancel = MotionEvent.obtain(event)
                cancel.action = MotionEvent.ACTION_CANCEL
                super.dispatchTouchEvent(cancel)
                cancel.recycle()
            } else if (!dragging && !wasDragging) {
                super.dispatchTouchEvent(event)
            }
            return true
        }

        override fun dispatchHoverEvent(event: MotionEvent): Boolean {
            when (event.actionMasked) {
                MotionEvent.ACTION_HOVER_ENTER -> eventAt("enter", event)
                MotionEvent.ACTION_HOVER_EXIT -> eventAt("leave", event)
            }
            return super.dispatchHoverEvent(event)
        }
    }
    private val bubbleParams = params().apply {
        flags = flags or LayoutParams.FLAG_NOT_TOUCHABLE
        alpha = passAlpha
    }
    private var bubble: TextView? = null
    private val hideBubble = Runnable { dismissBubble() }
    private var motion: ValueAnimator? = null
    private var scaleAnimation: ValueAnimator? = null
    private var fade: ValueAnimator? = null
    private var patrol: Runnable? = null
    private val config = ViewConfiguration.get(context)
    private var downX = 0f
    private var downY = 0f
    private var startX = 0
    private var startY = 0
    private var pressed = false
    private var gesture = 0L
    private var canDrag = false
    private var dragging = false
    private var moved = false
    private var menu = false
    private var lastMove = 0L
    private var lastTap = 0L
    private var tapX = 0f
    private var tapY = 0f
    private val longPress = Runnable {
        if (pressed && !moved) {
            menu = true
            send("contextmenu", tapX.roundToInt(), tapY.roundToInt())
        }
    }

    init {
        live?.let { content.addView(it.view, FrameLayout.LayoutParams(-1, -1)) }
        root.addView(content, FrameLayout.LayoutParams(-1, -1))
        root.setBackgroundColor(if (p.optBoolean("transparent", content.mode == "sprite")) Color.TRANSPARENT else Color.WHITE)
        reflow()
        content.update(p)
    }

    private fun params() = LayoutParams(
        1, 1,
        if (Build.VERSION.SDK_INT >= 26) LayoutParams.TYPE_APPLICATION_OVERLAY else LayoutParams.TYPE_PHONE,
        LayoutParams.FLAG_NOT_FOCUSABLE or LayoutParams.FLAG_NOT_TOUCH_MODAL or LayoutParams.FLAG_HARDWARE_ACCELERATED,
        PixelFormat.TRANSLUCENT
    ).apply { gravity = Gravity.TOP or Gravity.LEFT }

    fun attach() {
        if (attached || disposed) return
        reflow()
        try {
            wm.addView(root, window)
            attached = true
        } catch (e: RuntimeException) {
            dispose()
            throw e
        }
    }

    fun state(): Map<String, Any> = mapOf(
        "id" to id, "mode" to content.mode, "x" to window.x, "y" to window.y,
        "width" to window.width, "height" to window.height, "visible" to (visible && attached),
        "alwaysOnTop" to true, "clickThrough" to through, "draggable" to draggable,
        "scale" to content.scaleX, "opacity" to opacity
    ) + (live?.let { mapOf("model" to it.name, "loaded" to it.loaded, "title" to it.name) } ?: emptyMap())

    fun reflow() {
        if (disposed) return
        if (Build.VERSION.SDK_INT >= 30) {
            val metrics = wm.currentWindowMetrics
            val insets = metrics.windowInsets.getInsetsIgnoringVisibility(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
            screen.set(0, 0, metrics.bounds.width() - insets.left - insets.right, metrics.bounds.height() - insets.top - insets.bottom)
        } else {
            wm.defaultDisplay.getRectSize(screen)
        }
        window.width = requestedWidth.coerceIn(16, maxOf(16, screen.width() * 2 / 3))
        window.height = requestedHeight.coerceIn(16, maxOf(16, screen.height() * 2 / 3))
        window.flags = if (through) window.flags or LayoutParams.FLAG_NOT_TOUCHABLE else window.flags and LayoutParams.FLAG_NOT_TOUCHABLE.inv()
        root.visibility = if (visible) View.VISIBLE else View.GONE
        live?.setVisible(visible)
        refresh()
    }

    private val maxX get() = maxOf(0, screen.width() - window.width)
    private val maxY get() = maxOf(0, screen.height() - window.height)

    private fun refresh(x: Int = window.x, y: Int = window.y) {
        window.x = x.coerceIn(0, maxX)
        window.y = y.coerceIn(0, maxY)
        window.alpha = if (through) minOf(opacity, passAlpha) else opacity
        if (!attached) return
        try {
            wm.updateViewLayout(root, window)
            bubble?.let { positionBubble(it, false) }
        } catch (e: RuntimeException) {
            dispose()
            close()
        }
    }

    private fun send(type: String, x: Int = window.x, y: Int = window.y) {
        emit(mapOf("id" to id, "type" to type, "data" to mapOf("id" to id, "x" to x, "y" to y)))
    }

    private fun eventAt(type: String, e: MotionEvent) = send(type, e.x.roundToInt(), e.y.roundToInt())

    private fun finishTouch() {
        main.removeCallbacks(longPress)
        pressed = false
        val ended = dragging
        dragging = false
        if (ended) send("dragend")
    }

    private fun touch(e: MotionEvent): Boolean {
        if (e.actionMasked == MotionEvent.ACTION_DOWN) {
            hitbox?.let {
                val x = e.x - it.optInt("x")
                val y = e.y - it.optInt("y")
                if (it.optInt("w") > 0 && it.optInt("h") > 0 && (x < 0 || x >= it.optInt("w") || y < 0 || y >= it.optInt("h"))) return false
            }
            pressed = true
            moved = false
            downX = e.rawX
            downY = e.rawY
            startX = window.x
            startY = window.y
            val token = ++gesture
            val web = content.getChildAt(0) as? WebView
            canDrag = draggable && web == null
            if (draggable && web != null && web.width > 0 && web.height > 0) {
                val x = ((e.x / web.width - 0.5f) / content.scaleX + 0.5f)
                val y = ((e.y / web.height - 0.5f) / content.scaleY + 0.5f)
                val query = "!(document.elementFromPoint(innerWidth*$x,innerHeight*$y)||document.body).closest('a,button,input,textarea,select,label,[contenteditable],[role=button]')"
                web.evaluateJavascript(query) { result ->
                    if (pressed && gesture == token) canDrag = result == "true"
                }
            }
            menu = e.isButtonPressed(MotionEvent.BUTTON_SECONDARY)
            if (menu) eventAt("contextmenu", e) else main.postDelayed(longPress, ViewConfiguration.getLongPressTimeout().toLong())
            tapX = e.x
            tapY = e.y
            return true
        }
        if (!pressed) return false
        when (e.actionMasked) {
            MotionEvent.ACTION_MOVE -> {
                val dx = e.rawX - downX
                val dy = e.rawY - downY
                if (!dragging && hypot(dx, dy) > config.scaledTouchSlop) {
                    moved = true
                    main.removeCallbacks(longPress)
                    if (canDrag && !menu) {
                        stopMotion()
                        dragging = true
                        lastMove = 0
                        send("dragstart")
                    }
                }
                if (dragging) {
                    refresh(startX + dx.roundToInt(), startY + dy.roundToInt())
                    if (dragging && e.eventTime - lastMove >= 50) {
                        lastMove = e.eventTime
                        send("dragmove")
                    }
                }
            }
            MotionEvent.ACTION_UP -> {
                if (!moved && !menu) {
                    val double = lastTap != 0L && e.eventTime - lastTap <= ViewConfiguration.getDoubleTapTimeout() &&
                        hypot(e.rawX - previousX, e.rawY - previousY) <= config.scaledDoubleTapSlop
                    lastTap = if (double) 0 else e.eventTime
                    previousX = e.rawX
                    previousY = e.rawY
                    eventAt(if (double) "dblclick" else "click", e)
                }
                finishTouch()
            }
            MotionEvent.ACTION_CANCEL -> finishTouch()
        }
        return true
    }

    private var previousX = 0f
    private var previousY = 0f

    private fun stopMotion() {
        motion?.cancel()
        motion = null
        patrol?.let { main.removeCallbacks(it) }
        patrol = null
    }

    private fun animate(p: JSONObject, ms: Long, frame: (Float) -> Unit): ValueAnimator? {
        val time = p.optLong("duration", ms)
        if (time <= 0) {
            frame(1f)
            return null
        }
        return ValueAnimator.ofFloat(0f, 1f).apply {
            duration = time
            interpolator = when (p.optString("easing")) {
                "linear" -> LinearInterpolator()
                "easeIn" -> AccelerateInterpolator()
                "easeOut" -> DecelerateInterpolator()
                "bounce" -> BounceInterpolator()
                else -> AccelerateDecelerateInterpolator()
            }
            addUpdateListener { if (!disposed) frame(it.animatedFraction.coerceIn(0f, 1f)) }
            start()
        }
    }

    private fun move(method: String, p: JSONObject) {
        stopMotion()
        val x = window.x
        val y = window.y
        val relative = method.endsWith("moveBy")
        val targetX = if (relative) (x.toLong() + p.optInt("dx")).coerceIn(0L, maxX.toLong()).toInt() else p.optInt("x", x).coerceIn(0, maxX)
        val targetY = if (relative) (y.toLong() + p.optInt("dy")).coerceIn(0L, maxY.toLong()).toInt() else p.optInt("y", y).coerceIn(0, maxY)
        if (method == "window.moveBy") return refresh(targetX, targetY)
        motion = animate(p, if (method == "pet.jump") 600 else 400) { t ->
            when (method) {
                "pet.jump" -> refresh(x, y - (p.optInt("height", 60).coerceIn(0, y) * sin(PI * t)).roundToInt())
                "pet.shake" -> refresh(x + (p.optInt("intensity", 8).coerceIn(0, maxX) * sin(8 * PI * t)).roundToInt(), y)
                else -> refresh(x + ((targetX - x) * t).roundToInt(), y + ((targetY - y) * t).roundToInt())
            }
        }
    }

    private fun startPatrol(p: JSONObject) {
        stopMotion()
        val left = p.optInt("left")
        val right = p.optInt("right", Int.MAX_VALUE)
        val speed = p.optInt("speed", 60).takeIf { it > 0 }?.coerceAtMost(2000) ?: 60
        patrol = object : Runnable {
            var last = SystemClock.uptimeMillis()
            var pos = window.x.toDouble()
            var direction = 1

            override fun run() {
                if (disposed || patrol !== this) return
                val now = SystemClock.uptimeMillis()
                val lo = minOf(left, right).coerceIn(0, maxX)
                val hi = maxOf(left, right).coerceIn(0, maxX)
                if (visible && attached) {
                    pos += direction * speed * (now - last) / 1000.0
                    if (pos >= hi) direction = -1 else if (pos <= lo) direction = 1
                    pos = pos.coerceIn(lo.toDouble(), hi.toDouble())
                    if (pos.roundToInt() != window.x) refresh(pos.roundToInt())
                }
                last = now
                if (patrol === this) main.postDelayed(this, 30)
            }
        }.also { main.post(it) }
    }

    private fun color(value: String, fallback: Int): Int = runCatching {
        if (!value.startsWith("rgba(")) Color.parseColor(value) else {
            val parts = value.removePrefix("rgba(").removeSuffix(")").split(',').map { it.trim().toDouble() }
            Color.argb((parts[3].coerceIn(0.0, 1.0) * 255).roundToInt(), parts[0].toInt().coerceIn(0, 255),
                parts[1].toInt().coerceIn(0, 255), parts[2].toInt().coerceIn(0, 255))
        }
    }.getOrDefault(fallback)

    private fun positionBubble(view: TextView, add: Boolean) {
        val width = maxOf(1, minOf(screen.width() - 1, (300 * context.resources.displayMetrics.density).roundToInt()))
        val height = maxOf(1, screen.height() / 3)
        view.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.AT_MOST), View.MeasureSpec.makeMeasureSpec(height, View.MeasureSpec.AT_MOST))
        bubbleParams.apply {
            this.width = view.measuredWidth.coerceIn(1, width)
            this.height = view.measuredHeight.coerceIn(1, height)
            x = (window.x + (window.width - this.width) / 2).coerceIn(0, maxOf(0, screen.width() - this.width))
            y = if (window.y >= this.height) window.y - this.height else minOf(window.y + window.height, screen.height() - this.height).coerceAtLeast(0)
        }
        if (add) wm.addView(view, bubbleParams) else wm.updateViewLayout(view, bubbleParams)
    }

    private fun dismissBubble() {
        main.removeCallbacks(hideBubble)
        bubble?.let { runCatching { wm.removeViewImmediate(it) } }
        bubble = null
    }

    private fun say(p: JSONObject) {
        dismissBubble()
        val message = p.optString("text").take(4096)
        if (!visible || !attached || message.isEmpty()) return
        val style = p.optJSONObject("style") ?: JSONObject()
        val pad = (8 * context.resources.displayMetrics.density).roundToInt()
        val view = TextView(context).apply {
            text = message
            maxLines = 6
            setPadding(2 * pad, pad, 2 * pad, pad)
            textSize = style.optInt("fontSize", 14).coerceIn(6, 64).toFloat()
            setTextColor(color(style.optString("color"), Color.DKGRAY))
            background = GradientDrawable().apply {
                setColor(color(style.optString("background"), Color.WHITE))
                cornerRadius = style.optInt("radius", 12).coerceIn(0, 128) * context.resources.displayMetrics.density
            }
        }
        positionBubble(view, true)
        bubble = view
        main.postDelayed(hideBubble, p.optLong("duration", 3000).coerceAtLeast(0))
    }

    fun command(method: String, p: JSONObject) {
        if (disposed) return
        when (method) {
            "window.close", "pet.close" -> close()
            "window.update", "pet.update" -> {
                if (p.has("x") || p.has("y")) stopMotion()
                window.x = p.optInt("x", window.x)
                window.y = p.optInt("y", window.y)
                requestedWidth = p.optInt("width", requestedWidth)
                requestedHeight = p.optInt("height", requestedHeight)
                visible = p.optBoolean("visible", visible)
                through = p.optBoolean("clickThrough", through)
                draggable = p.optBoolean("draggable", draggable)
                if (p.has("hitbox")) hitbox = p.optJSONObject("hitbox")
                if (!visible) dismissBubble()
                if (!visible || through || !draggable) finishTouch()
                content.update(p)
                reflow()
            }
            "pet.setClickThrough" -> {
                through = p.optBoolean("enabled")
                if (through) finishTouch()
                reflow()
            }
            "pet.hitbox" -> hitbox = p.takeIf { it.optInt("w") > 0 && it.optInt("h") > 0 }
            "window.moveBy", "pet.moveTo", "pet.moveBy", "pet.jump", "pet.shake" -> move(method, p)
            "pet.patrol" -> startPatrol(p)
            "pet.stop" -> stopMotion()
            "pet.scale" -> {
                scaleAnimation?.cancel()
                val from = content.scaleX
                val to = p.optDouble("factor", 1.0).coerceIn(0.1, 10.0).toFloat()
                scaleAnimation = animate(p, 300) {
                    content.scaleX = from + (to - from) * it
                    content.scaleY = content.scaleX
                }
            }
            "pet.opacity" -> {
                fade?.cancel()
                val from = opacity
                val to = p.optDouble("value", 1.0).coerceIn(0.0, 1.0).toFloat()
                fade = animate(p, 300) {
                    opacity = from + (to - from) * it
                    refresh()
                }
            }
            "pet.say", "pet.bubble" -> say(p)
            else -> content.command(method, p)
        }
    }

    fun dispose() {
        if (disposed) return
        disposed = true
        stopMotion()
        scaleAnimation?.cancel()
        fade?.cancel()
        main.removeCallbacksAndMessages(null)
        dismissBubble()
        if (attached) runCatching { wm.removeViewImmediate(root) }
        attached = false
        live?.dispose()
        content.dispose()
    }
}
