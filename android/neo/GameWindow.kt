package org.lunalauncher.neo

import android.app.Activity
import android.graphics.Color
import android.view.*
import android.widget.*

/** A floating Activity in the launcher's task. The JVM still owns its own process. */
class GameWindow(private val host: Activity, private val content: FrameLayout,
                 menu: () -> Unit) {
    private val window = host.window
    private fun dp(n: Int) = (host.resources.displayMetrics.density * n).toInt()
    private val bar = LinearLayout(host)
    private val corner = TextView(host)
    var full = false
        private set
    private var x = dp(64)
    private var y = dp(36)
    private var w = Int.MAX_VALUE
    private var h = Int.MAX_VALUE

    init {
        val root = FrameLayout(host)
        root.setBackgroundColor(Color.BLACK)
        root.addView(content)
        bar.setBackgroundColor(0xff202938.toInt())
        root.addView(bar, FrameLayout.LayoutParams(-1, dp(40)))
        fun label(title: String, hint: String, weight: Float, action: () -> Unit) =
            TextView(host).apply {
                text = title
                contentDescription = hint
                gravity = Gravity.CENTER
                setTextColor(Color.WHITE)
                textSize = if (weight > 0) 15f else 22f
                setOnClickListener { action() }
                bar.addView(this, LinearLayout.LayoutParams(dp(48), -1, weight))
            }
        drag(label("Luna   ·   Minecraft", "拖动窗口", 1f) {}, false)
        label("⋯", "游戏菜单", 0f, menu)
        label("⛶", "全屏", 0f) { toggle() }
        corner.apply {
            text = "◢"
            gravity = Gravity.BOTTOM or Gravity.RIGHT
            contentDescription = "调整窗口大小"
            setTextColor(Color.WHITE)
            textSize = 22f
        }
        root.addView(corner, FrameLayout.LayoutParams(dp(32), dp(32), Gravity.BOTTOM or Gravity.RIGHT))
        drag(corner, true)
        window.setGravity(Gravity.TOP or Gravity.LEFT)
        window.addFlags(WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL)
        host.setContentView(root)
        fit()
    }

    fun toggle() {
        full = !full
        fit()
    }

    fun fit() {
        val config = host.resources.configuration
        val maxW = dp(config.screenWidthDp)
        val maxH = dp(config.screenHeightDp - 48).coerceAtLeast(dp(300))
        if (w == Int.MAX_VALUE) {
            w = maxW - 2*x
            h = maxH - 2*y
        }
        w = w.coerceIn(minOf(dp(480), maxW), maxW)
        h = h.coerceIn(minOf(dp(300), maxH), maxH)
        x = x.coerceIn(0, maxW-w)
        y = y.coerceIn(0, maxH-h)
        bar.visibility = if (full) View.GONE else View.VISIBLE
        corner.visibility = bar.visibility
        content.layoutParams = FrameLayout.LayoutParams(-1,-1).apply { topMargin = if (full) 0 else dp(40) }
        window.decorView.systemUiVisibility = if (full) 5894 else 0
        window.attributes = window.attributes.apply {
            width = if (full) -1 else w
            height = if (full) -1 else h
            x = if (full) 0 else this@GameWindow.x
            y = if (full) 0 else this@GameWindow.y
        }
    }

    private fun drag(view: View, resize: Boolean) {
        var startX = 0f
        var startY = 0f
        var lastResize = 0L
        view.setOnTouchListener { _, e ->
            when (e.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    startX = e.rawX - (if (resize) w else x)
                    startY = e.rawY - (if (resize) h else y)
                }
                MotionEvent.ACTION_MOVE, MotionEvent.ACTION_UP -> {
                    // Each Surface resize reallocates game framebuffers. Always apply the final size.
                    if (resize && e.actionMasked == MotionEvent.ACTION_MOVE &&
                        e.eventTime - lastResize < 150L) return@setOnTouchListener true
                    lastResize = e.eventTime
                    val dx = (e.rawX-startX).toInt()
                    val dy = (e.rawY-startY).toInt()
                    if (resize) { w = dx; h = dy } else { x = dx; y = dy }
                    fit()
                }
            }
            true
        }
    }
}
