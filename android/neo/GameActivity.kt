package org.lunalauncher.neo

import android.app.Activity
import android.app.AlertDialog
import android.graphics.Color
import android.webkit.*
import android.net.LocalSocket
import android.net.LocalSocketAddress
import android.os.Bundle
import android.os.Process
import android.system.Os
import android.view.*
import android.widget.*
import java.io.File
import java.util.zip.ZipInputStream
import kotlin.concurrent.thread
import org.json.JSONArray
import org.json.JSONObject
import org.lwjgl.glfw.CallbackBridge as Input
import net.kdt.pojavlaunch.utils.JREUtils
import org.lunalauncher.android.LunaActivity

class GameActivity : Activity(), SurfaceHolder.Callback {
    private companion object { var webConfigured = false }

    // SDL resolves this instance method on the host Activity through JNI.
    @androidx.annotation.Keep
    fun messageboxShowMessageBox(flags: Int, title: String?, message: String?,
                                 buttonFlags: IntArray?, buttonIds: IntArray?,
                                 buttonTexts: Array<String>?, colors: IntArray?): Int =
        org.libsdl.app.SDLActivity.messageboxShowMessageBox(this, flags, title, message,
            buttonFlags, buttonIds, buttonTexts, colors)

    // Keep the backend at foreground service-client priority while the WebView is backgrounded.
    private val owner = object : android.content.ServiceConnection {
        override fun onServiceConnected(name: android.content.ComponentName, service: android.os.IBinder) {}
        override fun onServiceDisconnected(name: android.content.ComponentName) { finishGame(-1,"Launcher stopped") }
    }
    private val socket = LocalSocket()
    private lateinit var controls: WebView
    private lateinit var status: TextView
    private var panel: GameWindow? = null
    private lateinit var frame: FrameLayout
    private lateinit var game: SurfaceView
    @Volatile private var remote: GameRemote? = null
    private var remoteBound = false
    private val remoteHost = object : android.content.ServiceConnection {
        override fun onServiceConnected(name: android.content.ComponentName, service: android.os.IBinder) {}
        override fun onServiceDisconnected(name: android.content.ComponentName) = stopRemote()
    }
    private fun stopRemote() {
        revoked = true
        remote?.close()
        remote = null
        if (remoteBound) {
            unbindService(remoteHost)
            remoteBound = false
        }
    }
    @Volatile private var revoked = false
    private var stopReceiver: android.content.BroadcastReceiver? = null
    private val remotePad = mutableMapOf<Int,Int>()
    private val remoteSticks = mutableMapOf<Int,Triple<Int,Float,Float>>()

    private fun remoteAction(request: JSONObject, down: Boolean, owner: Int) {
        if (down) check(hardwareEnabled)
        val type = request.getString("type")
        val codes = request.optJSONArray("keys")
        val x = request.optDouble("x",0.0).toFloat()
        val y = request.optDouble("y",0.0).toFloat()
        require(x.isFinite() && y.isFinite())
        when(type) {
            "click", "look" -> {
                if (down) {
                    if (type == "click") {
                        check(!SdlBridge.grabbed() && x in 0f..1f && y in 0f..1f)
                        cursorX = x * (viewport.width-1)
                        cursorY = y * (viewport.height-1)
                    } else {
                        check(SdlBridge.grabbed() && x in -4096f..4096f && y in -4096f..4096f)
                        cursorX += x
                        cursorY += y
                    }
                    SdlBridge.cursor(if (type == "look") x else cursorX, if (type == "look") y else cursorY, type == "look")
                    Input.nativeSendCursorPos(cursorX,cursorY)
                }
                if (type == "click") key(-1,down,owner)
            }
            "keys" -> {
                require(codes != null && codes.length() in 1..16)
                val keys = List(codes.length()) { codes.getInt(it) }
                require(keys.all { it in -3..-1 || it in 32..348 })
                for (code in keys) key(code,down,owner)
            }
            "pad" -> {
                val index = request.getInt("index")
                require(index in 0..16)
                if (down) remotePad[owner] = index else remotePad.remove(owner)
                updatePad()
            }
            "stick" -> {
                val index = request.getInt("index")
                require(index in 0..1 && x in -1f..1f && y in -1f..1f)
                if (down) remoteSticks[owner] = Triple(index,x,y) else remoteSticks.remove(owner)
                updatePad()
            }
            else -> error("Unknown action")
        }
    }
    private var started = false
    @Volatile private var enabled = true
    private val held = mutableMapOf<Int, MutableSet<Int>>()
    private lateinit var devices: GameDevices
    private var editing = false
    private val touchPad = BooleanArray(17)
    private val touchAxes = FloatArray(4)
    private var aiming = false
    private var clicking = false
    private var lastX = 0f
    private var lastY = 0f
    private lateinit var pointer: View
    private var trackpad = false
    private var dragged = false
    private var startX = 0f
    private var startY = 0f
    private lateinit var viewport: GameDisplay
    private val firstSurface = java.util.concurrent.CompletableFuture<GameDisplay>()
    private fun configureDisplay(spec: String) {
        fun layoutGame() {
            if (frame.width <= 0 || frame.height <= 0) return
            val next = GameDisplay.calculate(frame.width, frame.height, spec)
            if (::viewport.isInitialized && viewport == next) return
            viewport = next
            game.holder.setFixedSize(next.width, next.height)
            game.layoutParams = FrameLayout.LayoutParams(next.viewWidth,next.viewHeight,Gravity.TOP or Gravity.LEFT).apply {
                leftMargin = next.left
                topMargin = next.top
            }
            game.visibility = View.VISIBLE
            if (trackpad) showPointer()
            android.util.Log.i("LunaGame", "Display "+next+" in "+frame.width+"x"+frame.height)
        }
        frame.addOnLayoutChangeListener { _,_,_,_,_,_,_,_,_ -> layoutGame() }
        layoutGame()
    }
    private var cursorX = 0f
    private var cursorY = 0f

    // SDL infers portrait from its temporary 320x480 OpenGL window. Keep the
    // manifest's landscape policy for the actual Android surface.
    override fun setRequestedOrientation(requestedOrientation: Int) {
        super.setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE)
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        check(bindService(android.content.Intent(this,LauncherService::class.java),owner,BIND_AUTO_CREATE))
        if (android.os.Build.VERSION.SDK_INT >= 33) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(
                android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, ::gameMenu)
        }
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        frame = object : FrameLayout(this) {
            override fun dispatchCapturedPointerEvent(event: MotionEvent): Boolean =
                (hardwareEnabled && devices.mouse(event, true)) || super.dispatchCapturedPointerEvent(event)
        }.apply { isFocusableInTouchMode = true }
        game = SurfaceView(this).apply {
            // A Vulkan swapchain cannot present to a Surface destroyed on Home.
            if (android.os.Build.VERSION.SDK_INT >= 34)
                setSurfaceLifecycle(SurfaceView.SURFACE_LIFECYCLE_FOLLOWS_ATTACHMENT)
        }
        stopReceiver = stopReceiver { stopRemote() }
        if (intent.getBooleanExtra("remote",false)) {
            remoteBound = bindService(android.content.Intent(this,RemoteHostService::class.java),remoteHost,BIND_AUTO_CREATE)
        }
        // Wait for the instance preferences before allocating the first buffer.
        game.visibility = View.GONE
        frame.setBackgroundColor(Color.BLACK)
        frame.addView(game)
        // Tauri owns the default WebView directory in the launcher process.
        if (android.os.Build.VERSION.SDK_INT >= 28 && !webConfigured) {
            WebView.setDataDirectorySuffix("game")
            webConfigured = true
        }
        controls = WebView(this).apply {
            setLayerType(View.LAYER_TYPE_SOFTWARE, null)
            setBackgroundColor(Color.TRANSPARENT)
            visibility = View.GONE
            settings.apply {
                javaScriptEnabled = true
                allowFileAccess = false
                allowContentAccess = false
                blockNetworkLoads = true
            }
            webViewClient = object : WebViewClient() {
                override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest) = true
            }
        }
        WebView.setWebContentsDebuggingEnabled(false)
        frame.addView(controls)
        pointer = object : View(this) {
            private val paint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply {
                strokeJoin = android.graphics.Paint.Join.ROUND
                strokeWidth = 2.5f
            }
            private val arrow = android.graphics.Path().apply {
                moveTo(2f, 2f); lineTo(2f, 20f); lineTo(7f, 15f)
                lineTo(11f, 24f); lineTo(15f, 22f); lineTo(11f, 14f); lineTo(19f, 14f); close()
            }
            override fun onDraw(canvas: android.graphics.Canvas) {
                canvas.scale(width / 26f, height / 26f)
                paint.style = android.graphics.Paint.Style.STROKE
                paint.color = Color.BLACK
                canvas.drawPath(arrow, paint)
                paint.style = android.graphics.Paint.Style.FILL
                paint.color = Color.WHITE
                canvas.drawPath(arrow, paint)
            }
        }.apply {
            visibility = View.GONE
            isClickable = false
            importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
        }
        frame.addView(pointer, FrameLayout.LayoutParams(dp(26), dp(26)))
        status = TextView(this).apply {
            text = "正在准备游戏运行环境…"
            gravity = Gravity.CENTER
            setTextColor(Color.WHITE)
            setBackgroundColor(0x99000000.toInt())
        }
        frame.addView(status,FrameLayout.LayoutParams(-1,dp(40),Gravity.CENTER))
        game.setOnTouchListener { _, e -> touch(e) }
        devices = GameDevices(frame, ::key, { x,y,relative ->
            val rx = if (relative) viewport.deltaX(x) else viewport.x(x)
            val ry = if (relative) viewport.deltaY(y) else viewport.y(y)
            SdlBridge.cursor(rx, ry, relative)
            cursorX = if (relative) cursorX + rx else rx
            cursorY = if (relative) cursorY + ry else ry
            Input.nativeSendCursorPos(cursorX,cursorY)
        }, ::updatePad)
        devices.start()
        game.holder.addCallback(this)
        thread(name="LunaGame") {
            try { launch() } catch (e: Throwable) {
                android.util.Log.e("LunaGame","Startup failed",e)
                finishGame(-1,e.message ?: "Game startup failed")
            }
        }
        if (android.os.Build.VERSION.SDK_INT >= 27 && resources.configuration.smallestScreenWidthDp >= 600) {
            panel = GameWindow(this, frame, ::gameMenu)
        } else {
            window.decorView.systemUiVisibility = 5894
            setContentView(frame)
        }
    }

    override fun onConfigurationChanged(config: android.content.res.Configuration) {
        super.onConfigurationChanged(config)
        panel?.fit()
    }
    private fun dp(size: Int) = (resources.displayMetrics.density * size).toInt()
    private val hardwareEnabled get() = started && !(editing && enabled) && hasWindowFocus()

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (hardwareEnabled) {
            SdlBridge.key(event)
            if (devices.keyboard(event)) return true
        }
        return super.dispatchKeyEvent(event)
    }

    private fun mouse(event: MotionEvent): Boolean {
        if (!hardwareEnabled || !event.isFromSource(InputDevice.SOURCE_MOUSE)) return false
        val location = IntArray(2)
        frame.getLocationInWindow(location)
        val copy = MotionEvent.obtain(event)
        copy.offsetLocation(-location[0].toFloat(), -location[1].toFloat())
        return try {
            copy.y >= 0 && (panel?.full != false || copy.x < frame.width-dp(32) || copy.y < frame.height-dp(32)) &&
                (if (!SdlBridge.grabbed() && !viewport.contains(copy.x,copy.y)) {
                    // Release held buttons when dragging across a letterbox edge.
                    devices.leaveViewport(copy.deviceId)
                    true
                } else devices.mouse(copy))
        } finally { copy.recycle() }
    }

    override fun dispatchTouchEvent(event: MotionEvent): Boolean =
        mouse(event) || super.dispatchTouchEvent(event)

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        if (hardwareEnabled) SdlBridge.motion(event)
        return (hardwareEnabled && devices.joystick(event)) || mouse(event) || super.dispatchGenericMotionEvent(event)
    }

    private fun key(code: Int, down: Boolean, owner: Int = Int.MIN_VALUE, scan: Int = 0, mods: Int = 0) {
        if (down) {
            val owners = held.getOrPut(code) { mutableSetOf() }
            if (!owners.add(owner) || owners.size > 1) return
        } else {
            val owners = held[code] ?: return
            if (!owners.remove(owner) || owners.isNotEmpty()) return
            held.remove(code)
        }
        SdlBridge.button(code, down, cursorX, cursorY)
        if (code < 0) Input.nativeSendMouseButton(-code-1, if(down) 1 else 0, mods)
        else Input.nativeSendKey(code, scan, if(down) 1 else 0, mods)
    }
    // Amethyst exposes the same GLFWgamepadstate to ART and the game JVM.
    private lateinit var buttons: java.nio.ByteBuffer
    private lateinit var axes: java.nio.FloatBuffer
    private fun updatePad() {
        if (!::axes.isInitialized) return
        for (i in 0..14) buttons.put(i, if (touchPad[i] || remotePad.containsValue(i) || devices.pressed(i)) 1 else 0)
        for (i in 0..2 step 2) {
            val source = if (touchAxes[i] != 0f || touchAxes[i+1] != 0f) touchAxes else devices.axes
            val stick = remoteSticks.values.lastOrNull { it.first == i/2 }
            axes.put(i, stick?.second ?: source[i])
            axes.put(i+1, stick?.third ?: source[i+1])
        }
        for (i in 4..5) axes.put(i, if (touchPad[i+11] || remotePad.containsValue(i+11) || devices.pressed(i+11)) 1f else devices.axes[i])
    }

    private fun reset() {
        cancelPendingTap()
        remotePad.clear()
        remoteSticks.clear()
        touchPad.fill(false)
        touchAxes.fill(0f)
        if (::devices.isInitialized) devices.reset()
        held.toMap().forEach { (code, owners) -> owners.toList().forEach { key(code, false, it) } }
        frame.removeCallbacks(holdTouch)
        aiming = false
        clicking = false
        controls.evaluateJavascript("window.releaseControls?.()", null)
    }

    private inner class ControlBridge(private val instance: String?) {
        // Pin the namespace before loading the WebView. Never accept a storage key from JS.
        private val layoutKey = if (instance == null) "layouts" else "layouts.instance.$instance"
        private val prefs = getSharedPreferences("game-layouts", MODE_PRIVATE)

        @JavascriptInterface fun grabbed() = SdlBridge.grabbed()
        @JavascriptInterface fun independent() = instance != null
        @JavascriptInterface fun load(): String {
            val existing = prefs.getString(layoutKey, null)
            if (existing != null || instance == null) return existing.orEmpty()
            val snapshot = prefs.getString("layouts", "").orEmpty()
            if (snapshot.isNotEmpty() && !save(snapshot)) throw java.io.IOException("Cannot copy layouts")
            return snapshot
        }
        @JavascriptInterface fun save(data: String): Boolean =
            data.length <= 131072 && prefs.edit().putString(layoutKey, data).commit()

        private fun dispatch(action: () -> Unit) = runOnUiThread {
            if (started && enabled && hasWindowFocus()) action()
        }

        @JavascriptInterface fun button(code: Int, down: Boolean) {
            if (code in -3..-1 || code in 32..348) dispatch {
                key(code, down)
            }
        }

        @JavascriptInterface fun stick(index: Int, x: Float, y: Float) = dispatch {
            if (index in 0..1 && x.isFinite() && y.isFinite()) {
                touchAxes[index * 2] = x.coerceIn(-1f, 1f)
                touchAxes[index * 2 + 1] = y.coerceIn(-1f, 1f)
                updatePad()
            }
        }

        @JavascriptInterface fun pad(index: Int, down: Boolean) = dispatch {
            if (index in touchPad.indices) {
                touchPad[index] = down
                updatePad()
            }
        }

        @JavascriptInterface fun editing(active: Boolean) = runOnUiThread {
            editing = active
            if (active) reset()
        }

        @JavascriptInterface fun typeKey(code: Int) = dispatch {
            if (code == 32 || code in 48..57 || code in 65..90) {
                if (341 !in held && 342 !in held) {
                    val c = if (340 in held) code.toChar() else code.toChar().lowercaseChar()
                    if (SdlBridge.getSdlEnabled()) org.libsdl.app.SDLActivity.onNativeTextInput(c.toString())
                    else { Input.nativeSendCharMods(c, if (340 in held) 1 else 0); Input.nativeSendChar(c) }
                }
            }
        }
        @JavascriptInterface fun keyboard() = dispatch { showKeyboard() }
        @JavascriptInterface fun toggleMouse() = dispatch { togglePointer() }
        @JavascriptInterface fun hide() = dispatch {
            reset()
            enabled = false
            controls.visibility = View.GONE
            Toast.makeText(this@GameActivity, "按系统返回键可重新显示按键", Toast.LENGTH_SHORT).show()
        }

        @JavascriptInterface fun aim(phase: Int, x: Float, y: Float) = dispatch {
            move(phase, x * controls.width, y * controls.height)
        }
    }

    private fun showKeyboard() {
        reset()
        val field = EditText(this).apply {
            hint = "输入文字后点发送"
            isSingleLine = true
            imeOptions = android.view.inputmethod.EditorInfo.IME_ACTION_DONE or
                android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI
            importantForAutofill = View.IMPORTANT_FOR_AUTOFILL_NO
        }
        val dialog = AlertDialog.Builder(this).setView(field)
            .setNegativeButton("取消", null).setPositiveButton("发送", null).create()
        dialog.setOnShowListener {
            val send = dialog.getButton(AlertDialog.BUTTON_POSITIVE)
            send.setOnClickListener {
                val text = field.text.toString()
                dialog.dismiss()
                frame.post {
                    if (!started || isFinishing) return@post
                    if (SdlBridge.getSdlEnabled()) org.libsdl.app.SDLActivity.onNativeTextInput(text)
                    else text.forEach { Input.nativeSendCharMods(it, 0); Input.nativeSendChar(it) }
                }
            }
            field.setOnEditorActionListener { _, _, _ -> send.performClick(); true }
            field.requestFocus()
            field.post { getSystemService(android.view.inputmethod.InputMethodManager::class.java)
                .showSoftInput(field, android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT) }
        }
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE)
        dialog.show()
    }

    private fun togglePointer() {
        reset()
        trackpad = !trackpad
        Toast.makeText(this, if (trackpad) "虚拟鼠标 · 滑动移动，轻点单击" else "直接触摸", Toast.LENGTH_SHORT).show()
        if (trackpad) {
            cursorX = viewport.width / 2f; cursorY = viewport.height / 2f
            SdlBridge.cursor(cursorX, cursorY, false)
            Input.nativeSendCursorPos(cursorX, cursorY)
        }
        showPointer()
    }

    private fun showPointer() {
        pointer.visibility = if (trackpad && !SdlBridge.grabbed()) View.VISIBLE else View.GONE
        pointer.x = viewport.screenX(cursorX) - dp(2)
        pointer.y = viewport.screenY(cursorY) - dp(2)
    }

    private val holdTouch = Runnable {
        if (aiming && !dragged && !clicking && hasWindowFocus()) {
            clicking = true
            key(-1, true, TOUCH_OWNER)
        }
    }
    private val TOUCH_OWNER = Int.MIN_VALUE + 8
    private var touchStartedAt = 0L
    private var pendingTap: Runnable? = null
    private fun cancelPendingTap() {
        pendingTap?.let { frame.removeCallbacks(it) }
        pendingTap = null
    }
    private fun tapButton(button: Int) {
        key(button, true, TOUCH_OWNER)
        key(button, false, TOUCH_OWNER)
    }
    private var beganGrabbed = false
    private fun move(phase: Int, x: Float, y: Float) {
        if (phase == 0) {
            if (aiming) return
            pendingTap?.let { cancelPendingTap(); it.run() }
            touchStartedAt = android.os.SystemClock.uptimeMillis()
            beganGrabbed = SdlBridge.grabbed()
            if (!beganGrabbed && !trackpad && !viewport.contains(x,y)) return
            frame.postDelayed(holdTouch, 360L)
            aiming = true
            dragged = false
            startX = x; startY = y
            lastX = x; lastY = y
        }
        if (!aiming) return
        val dx = viewport.deltaX(x - lastX)
        val dy = viewport.deltaY(y - lastY)
        val grabbed = SdlBridge.grabbed()
        if (grabbed || trackpad) { cursorX += dx; cursorY += dy }
        else { cursorX = viewport.x(x); cursorY = viewport.y(y) }
        if (!grabbed) {
            cursorX = cursorX.coerceIn(0f, (viewport.width - 1).coerceAtLeast(0).toFloat())
            cursorY = cursorY.coerceIn(0f, (viewport.height - 1).coerceAtLeast(0).toFloat())
        }
        if (!dragged && kotlin.math.hypot(x - startX, y - startY) > ViewConfiguration.get(this).scaledTouchSlop) {
            dragged = true
            frame.removeCallbacks(holdTouch)
            if (!grabbed && !trackpad && !clicking && phase == 1) {
                clicking = true
                key(-1, true, TOUCH_OWNER)
            }
        }
        lastX = x; lastY = y
        showPointer()
        SdlBridge.cursor(if (grabbed) dx else cursorX, if (grabbed) dy else cursorY, grabbed)
        Input.nativeSendCursorPos(cursorX,cursorY)
        if (phase >= 2) {
            frame.removeCallbacks(holdTouch)
            if (phase == 2 && !clicking && !dragged && grabbed == beganGrabbed) {
                // SDL menus can sample the previous frame's hover target when
                // DOWN and UP arrive in the same frame. Only defer very short
                // direct taps. Never defer gameplay, trackpad or drag events.
                val remaining = 40L - (android.os.SystemClock.uptimeMillis() - touchStartedAt)
                if (!grabbed && !trackpad && SdlBridge.getSdlEnabled() && remaining > 0) {
                    val tx = cursorX
                    val ty = cursorY
                    val tap = Runnable {
                        pendingTap = null
                        if (hasWindowFocus() && !SdlBridge.grabbed() && tx == cursorX && ty == cursorY)
                            tapButton(-1)
                    }
                    pendingTap = tap
                    frame.postDelayed(tap,remaining)
                } else tapButton(if (grabbed) -2 else -1)
            }
            if (clicking) key(-1, false, TOUCH_OWNER)
            clicking = false
            aiming = false
        }
    }
    private fun touch(e: MotionEvent): Boolean {
        if (!started) return true
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> move(0, e.x + game.left, e.y + game.top)
            MotionEvent.ACTION_MOVE -> move(1, e.x + game.left, e.y + game.top)
            MotionEvent.ACTION_UP -> move(2, e.x + game.left, e.y + game.top)
            MotionEvent.ACTION_CANCEL -> move(3, e.x + game.left, e.y + game.top)
        }
        return true
    }
    override fun onWindowFocusChanged(focused: Boolean) {
        super.onWindowFocusChanged(focused)
        if (!focused && ::controls.isInitialized) reset()
    }
    override fun onDestroy() {
        stopReceiver?.let { unregisterReceiver(it) }
        stopRemote()
        producer?.release()
        if (android.os.Build.VERSION.SDK_INT >= 31) gameLayer?.release()
        devices.stop()
        unbindService(owner)
        super.onDestroy()
        if (isFinishing) finishGame(1, "Game window closed")
    }
    override fun onPause() { reset(); super.onPause() }
    @Deprecated("Used before API 33")
    override fun onBackPressed() = gameMenu()
    private fun gameMenu() {
        val items = mutableListOf(if(enabled) "隐藏按键" else "显示按键", "发送 Esc", "编辑按键布局", "退出游戏")
        items.add(if (trackpad) "切换为直接触摸" else "启用虚拟鼠标 · 滑动移动，轻点单击")
        items.add("系统输入法")
        items.add("虚拟键盘")
        if (panel != null) items.add("切换窗口 / 全屏")
        val stop = items.size
        if (remote != null) items.add("停止远程测试")
        AlertDialog.Builder(this).setItems(items.toTypedArray()) { _, choice ->
            if (choice == stop) {
                sendBroadcast(android.content.Intent(STOP_REMOTE).setPackage(packageName))
                return@setItems
            }
            when(choice) {
                0 -> { reset(); enabled=!enabled; controls.visibility=if(enabled) View.VISIBLE else View.GONE }
                1 -> if(started) { key(256,true); key(256,false) }
                2 -> {
                    enabled = true
                    controls.visibility = View.VISIBLE
                    controls.evaluateJavascript("window.editControls()", null)
                }
                4 -> if (started) {
                    togglePointer()
                }
                5 -> showKeyboard()
                6 -> {
                    enabled = true
                    controls.visibility = View.VISIBLE
                    controls.evaluateJavascript("window.openKeyboard()", null)
                }
                7 -> panel?.toggle()
                3 -> AlertDialog.Builder(this).setMessage("强制退出会丢失未保存的进度，确定退出？")
                    .setNegativeButton("取消",null).setPositiveButton("退出") { _,_-> finishGame(1,"Game stopped") }.show()
            }
        }.show()
    }
    // SurfaceView can lose its buffer queue on Home even with attachment
    // lifecycle. Keep the producer owned by the game and only move its layer.
    private var gameLayer: SurfaceControl? = null
    private var producer: Surface? = null
    private fun renderHolder(holder: SurfaceHolder, width: Int, height: Int): SurfaceHolder {
        if (android.os.Build.VERSION.SDK_INT < 31) return holder
        val parent = game.surfaceControl ?: return holder
        val layer = gameLayer ?: SurfaceControl.Builder().setName("Luna game")
            .setBufferSize(width,height).setParent(parent).setOpaque(true).build().also { gameLayer = it }
        val target = producer ?: Surface(layer).also { producer = it }
        SurfaceControl.Transaction().use {
            it.reparent(layer,parent).setBufferSize(layer,width,height).setLayer(layer,1).setVisibility(layer,true).apply()
        }
        return object : SurfaceHolder by holder { override fun getSurface() = target }
    }
    override fun surfaceCreated(holder: SurfaceHolder) {}
    override fun surfaceDestroyed(holder: SurfaceHolder) {
        if (android.os.Build.VERSION.SDK_INT >= 31 && gameLayer != null) {
            SurfaceControl.Transaction().use { it.reparent(gameLayer!!,null).apply() }
            return
        }
        SdlBridge.detach()
        if(started) JREUtils.releaseBridgeWindow()
    }
    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (!::viewport.isInitialized || width != viewport.width || height != viewport.height) return
        val output = renderHolder(holder,width,height)
        if (started) {
            SdlBridge.attach(this, frame, output, width, height)
            JREUtils.setupBridgeWindow(output.surface)
            Input.nativeSendScreenSize(width,height)
            if (installedForLaunch) runtimeReady.complete(Unit)
            return
        }
        System.loadLibrary("pojavexec")
        System.loadLibrary("lunajvm")
        SdlBridge.attach(this, frame, output, width, height)
        Input.dpi = resources.displayMetrics.densityDpi.toFloat()
        buttons = Input.nativeCreateGamepadButtonBuffer()
        axes = Input.nativeCreateGamepadAxisBuffer().order(java.nio.ByteOrder.nativeOrder()).asFloatBuffer()
        updatePad()
        Input.nativeSetUseInputStackQueue(true)
        JREUtils.setupBridgeWindow(output.surface)
        started = true
        firstSurface.complete(viewport)
    }
    private fun send(json: JSONObject) {
        socket.outputStream.write((json.toString()+"\n").toByteArray())
    }
    private fun finishGame(code: Int, message: String = "") {
        runCatching { send(JSONObject().put("exit",code).put("error",message)) }
        Process.killProcess(Process.myPid())
    }
    private fun runtime(): File {
        val id = assets.open("runtime-id").bufferedReader().use { it.readText().trim() }
        val root = File(filesDir,"game-jre")
        val marker = File(root,".version")
        if (marker.exists() && marker.readText()==id) return root
        val temp = File(filesDir,"game-jre.tmp")
        temp.deleteRecursively(); check(temp.mkdirs())
        ZipInputStream(assets.open("luna-runtime.zip").buffered()).use { zip ->
            while(true) {
                val entry = zip.nextEntry ?: break
                val file = File(temp,entry.name)
                check(file.canonicalPath.startsWith(temp.canonicalPath+"/"))
                file.parentFile!!.mkdirs()
                file.outputStream().use { zip.copyTo(it) }
            }
        }
        File(temp,".version").writeText(id)
        root.deleteRecursively(); check(temp.renameTo(root))
        return root
    }
    private fun JSONArray.strings() = List(length()) { getString(it) }
    private val runtimeReady = java.util.concurrent.CompletableFuture<Unit>()
    private var installedForLaunch = false

    @Deprecated("Activity result callback")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: android.content.Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != 251) return
        if (resultCode != RESULT_OK) {
            runtimeReady.completeExceptionally(java.io.IOException(data?.getStringExtra("error") ?: "已取消安装 Java"))
            return
        }
        installedForLaunch = true
        if (game.holder.surface.isValid) runtimeReady.complete(Unit)
    }

    private fun runtimeForLaunch(bundled: File, choice: String, request: JSONObject): File {
        val majors = request.optJSONArray("javaMajors")
        try {
            return JavaRuntimes.select(filesDir, bundled, choice, majors)
        } catch (missing: JavaRuntimes.MissingRuntime) {
            if (!request.optBoolean("allowRuntimeDownload") || missing.major <= 0) throw missing
            runOnUiThread {
                runCatching {
                    startActivityForResult(android.content.Intent(this, RuntimeManager::class.java)
                        .putExtra("requiredJava", missing.major), 251)
                }.onFailure { runtimeReady.completeExceptionally(it) }
            }
            try {
                runtimeReady.get()
            } catch (e: java.util.concurrent.ExecutionException) {
                throw e.cause ?: e
            }
            return JavaRuntimes.select(filesDir, bundled, choice, majors)
        }
    }

    private fun launch() {
        socket.connect(LocalSocketAddress(File(filesDir,"game.sock").path,LocalSocketAddress.Namespace.FILESYSTEM))
        val input = socket.inputStream.bufferedReader()
        val request = JSONObject(input.readLine() ?: error("Missing launch request"))
        thread(name="LunaGameOwner") {
            runCatching { input.readLine() }
            Process.killProcess(Process.myPid())
        }
        val file = File(filesDir,"luna/webui/neo-ui-preferences.json")
        val prefs = if(file.exists()) JSONObject(file.readText()) else JSONObject()
        val instance = request.getString("instance")
        val settings = prefs.optJSONObject("android.game.instance.$instance")
        val bridge = ControlBridge(instance.takeIf { it.isNotBlank() && settings?.optString("layout") == "instance" })
        fun option(name: String): String {
            val local = settings?.optString(name)
            return local?.takeIf { it.isNotEmpty() && it!="inherit" } ?: prefs.optJSONObject("android.game")?.optString(name).orEmpty()
        }
        val spec = option("display")
        runOnUiThread { configureDisplay(spec) }
        val (width,height) = firstSurface.get(30,java.util.concurrent.TimeUnit.SECONDS)
        enabled = option("overlay")!="off"
        val lib = applicationInfo.nativeLibraryDir
        val directory = request.getString("directory")
        val env = mutableMapOf("POJAV_NATIVEDIR" to lib, "HOME" to directory, "TMPDIR" to cacheDir.path,
            "FORCE_VSYNC" to "false", "LIBGL_ES" to "2", "POJAVEXEC_EGL" to "libEGL.so",
            "AMETHYST_RENDERER" to "opengles2")
        val choice = option("renderer")
        val (renderer, graphics) = when (choice) {
            "mobileglues", "mobileglues-angle" -> {
                val angle = choice == "mobileglues-angle"
                val config = File(filesDir, choice).apply { mkdirs() }
                // MobileGlues uses an integer policy (3 = ForceEnable), not a boolean.
                // Keep the user's regular MobileGlues config untouched.
                if (angle) File(config, "config.json").writeText(JSONObject().put("enableANGLE", 3).toString())
                env.putAll(mapOf("AMETHYST_RENDERER" to "opengles_mobileglues", "LIBGL_ES" to "3",
                    "MG_DIR_PATH" to config.path, "SFPEW_EGL" to "libmobileglues.so",
                    "POJAVEXEC_EGL" to "libSimpleFPEWrapper.so", "LIBGL_EGL" to "libmobileglues.so"))
                (if (angle) "MobileGlues + SFPEW + ANGLE" else "MobileGlues + SFPEW") to "libSimpleFPEWrapper.so"
            }
            "zink" -> {
                env.putAll(mapOf("AMETHYST_RENDERER" to "opengles3_desktopgl_zink_kopper",
                    "POJAVEXEC_EGL" to "libEGL_mesa.so", "LIBGL_ES" to "3",
                    "LIBGL_DRIVERS_PATH" to lib, "MESA_GLSL_CACHE_DIR" to cacheDir.path,
                    "MESA_GL_VERSION_OVERRIDE" to "4.6COMPAT", "MESA_GLSL_VERSION_OVERRIDE" to "460",
                    "allow_higher_compat_version" to "true", "allow_glsl_extension_directive_midshader" to "true"))
                "Zink (Kopper)" to "libglxshim.so"
            }
            else -> {
                env.putAll(mapOf("LIBGL_MIPMAP" to "3", "LIBGL_NOERROR" to "1",
                    "LIBGL_NORMALIZE" to "1", "LIBGL_NOINTOVLHACK" to "1"))
                when (choice) {
                    "angle" -> {
                        env.putAll(mapOf("LIBGL_GLES" to "libGLESv2_angle.so", "LIBGL_EGL" to "libEGL_angle.so",
                            "POJAVEXEC_EGL" to "libEGL_angle.so"))
                        "Holy GL4ES + ANGLE" to "libgl4es_114.so"
                    }
                    "vgpu" -> "VGPU" to "libvgpu.so"
                    "krypton" -> "Krypton" to "libng_gl4es.so"
                    else -> "Holy GL4ES" to "libgl4es_114.so"
                }
            }
        }
        send(JSONObject().put("pid",Process.myPid()).put("renderer",renderer)
            .put("surfaceWidth", width).put("surfaceHeight", height))
        val bundled = runtime()
        val root = runtimeForLaunch(bundled, option("javaRuntime"), request)
        val javaLib = JavaRuntimes.configure(root, lib)
        android.util.Log.i("LunaGame", "Java runtime: $root ($javaLib)")
        env.forEach { (name,value) -> Os.setenv(name,value,true) }
        check(Input.prepare(directory)) { "Cannot prepare JVM. Check luna-game.log" }
        if (intent.getBooleanExtra("remote",false) && !revoked) {
            remote = GameRemote(game,{ producer ?: game.holder.surface },instance,::remoteAction)
            if (revoked) remote?.close()
        }
        // Load the selected EGL provider before LWJGL. Avoid silent fallback to system EGL.
        if (choice == "mobileglues" || choice == "mobileglues-angle") {
            System.loadLibrary("spirv-cross-c-shared")
            System.loadLibrary("mobileglues")
        }
        if (choice == "angle") System.loadLibrary("GLESv2_angle")
        val egl = env.getValue("POJAVEXEC_EGL")
        if (egl != "libEGL.so") System.load("$lib/$egl")
        android.util.Log.i("LunaGame", "GL=$graphics EGL=$egl")
        val libraries = request.getJSONArray("classpath").strings()
        val version = LoaderLaunch.lwjglVersion(libraries)
        val sdlVideo = libraries.any { it.contains("/org/lwjgl/lwjgl-sdl/") }
        val sdlLibrary = if (sdlVideo) "libluna_sdl_video.so" else "libSDL3.so"
        if (sdlVideo) {
            Os.setenv("LUNA_SDL_VIDEO", "1", true)
            if (request.getString("main").endsWith(".Foundation")) Os.setenv("LUNA_FOUNDATION", "1", true)
            val attach = java.util.concurrent.FutureTask { SdlBridge.enableVideo(game.holder, width, height) }
            runOnUiThread(attach)
            attach.get(10, java.util.concurrent.TimeUnit.SECONDS)
            Os.setenv("SDL_OPENGL_LIBRARY", "$lib/$graphics", true)
            if (egl != "libEGL.so") Os.setenv("SDL_EGL_LIBRARY", "$lib/$egl", true)
        }
        val lwjglLib = if (version == "3.3.3") lib else File(bundled,"lwjgl/native/$version").path
        android.util.Log.i("LunaGame","LWJGL $version, main=${request.getString("main")}")
        val bridgeJars = File(bundled,"lwjgl/java/$version").listFiles().orEmpty()
            .filter { it.extension == "jar" }.map { it.path }.sorted()
        val gameArgs = request.getJSONArray("arguments").strings()
        val requested = option("graphicsBackend")
        val supportsBackend = sdlVideo && libraries.any { path ->
            path.endsWith(".jar") && !path.contains("/org/lwjgl/") && runCatching {
                java.util.zip.ZipFile(path).use { it.getEntry("net/minecraft/client/PreferredGraphicsApi.class") != null }
            }.getOrDefault(false)
        }
        val effectiveArgs = LoaderLaunch.graphicsArguments(gameArgs, requested, supportsBackend)
        android.util.Log.i("LunaGame", "Graphics backend: requested=$requested supported=$supportsBackend")
        val launch = LoaderLaunch.prepare(bridgeJars, libraries,
            request.optJSONArray("jvmArguments")?.strings().orEmpty(), request.getString("main"),
            effectiveArgs, width, height)
        val jnaOptions = if (libraries.any { it.endsWith("/jna-5.19.1-mojang.jar") || it.endsWith("/jna-5.19.1.jar") })
            listOf("-Djna.boot.library.path=$lib") else emptyList()
        val legacyForge = request.getString("main").endsWith(".Foundation") ||
            libraries.any { it.contains("/net/minecraftforge/forge/1.12.") || it.contains("/net/minecraftforge/forge/1.7.") }
        if (legacyForge) {
            // The threaded FML splash needs a second desktop window. Preserve all
            // other splash properties, including custom pack colours and paths.
            val file = File(directory, "config/splash.properties")
            file.parentFile?.mkdirs()
            val original = if (file.isFile) file.readText(Charsets.ISO_8859_1) else ""
            val enabled = Regex("""(?m)^[ \t]*enabled[ \t]*[=:][ \t]*[^\r\n]*""")
            val patched = if (enabled.containsMatchIn(original)) enabled.replace(original, "enabled=false")
                else original.trimEnd() + "\nenabled=false\n"
            if (patched != original) file.writeText(patched, Charsets.ISO_8859_1)
        }
        val args = listOf("java") + launch.jvm + jnaOptions + listOf("-Djava.home=$root",
            "-Dfml.earlyprogresswindow=false", "-Djava.io.tmpdir=$cacheDir","-Duser.home=$directory","-Duser.dir=$directory","-Djava.awt.headless=true",
            "-Djava.library.path=$lwjglLib:$lib:$javaLib","-Dorg.lwjgl.librarypath=$lwjglLib",
            "-Dorg.lwjgl.shaderc.spirv_tools.libname=$lib/libluna_spirv_tools.so",
            "-Dorg.lwjgl.spvc.libname=$lib/libspirv-cross-c-shared.so",
            "-Dorg.lwjgl.sdl.libname=$lib/$sdlLibrary","-Dorg.lwjgl.system.allocator=system",
            "-Dorg.lwjgl.opengl.libname=$lib/$graphics","-Dorg.lwjgl.openal.libname=$lib/libopenal.so",
            "-Dglfwstub.windowWidth=$width","-Dglfwstub.windowHeight=$height") + launch.entry
        android.util.Log.i("LunaGame","Launching $renderer, overlay=$enabled, $width x $height")
        runOnUiThread {
            controls.addJavascriptInterface(bridge, "GameInput")
            controls.loadDataWithBaseURL("https://controls.invalid/", assets.open("controls.html").bufferedReader().use { it.readText() },
                "text/html", "utf-8", null)
            status.visibility=View.GONE
            controls.visibility=if(enabled) View.VISIBLE else View.GONE
        }
        finishGame(LunaActivity.nativeLaunchJvm(root.path,args.toTypedArray()))
    }
}
