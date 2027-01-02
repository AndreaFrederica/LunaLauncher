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
                        check(!Input.grabbed && x in 0f..1f && y in 0f..1f)
                        cursorX = x * (game.width-1)
                        cursorY = y * (game.height-1)
                    } else {
                        check(Input.grabbed && x in -4096f..4096f && y in -4096f..4096f)
                        cursorX += x
                        cursorY += y
                    }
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
    private var cursorX = 0f
    private var cursorY = 0f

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
        game = SurfaceView(this)
        stopReceiver = stopReceiver { stopRemote() }
        if (intent.getBooleanExtra("remote",false)) {
            remoteBound = bindService(android.content.Intent(this,RemoteHostService::class.java),remoteHost,BIND_AUTO_CREATE)
        }
        frame.addView(game)
        // Tauri owns the default WebView directory in the launcher process.
        if (android.os.Build.VERSION.SDK_INT >= 28) WebView.setDataDirectorySuffix("game")
        controls = WebView(this).apply {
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
        status = TextView(this).apply {
            text = "正在准备游戏运行环境…"
            gravity = Gravity.CENTER
            setTextColor(Color.WHITE)
            setBackgroundColor(0x99000000.toInt())
        }
        frame.addView(status,FrameLayout.LayoutParams(-1,dp(40),Gravity.CENTER))
        game.setOnTouchListener { _, e -> touch(e) }
        devices = GameDevices(frame, ::key, { x,y,relative ->
            cursorX = if (relative) cursorX + x else x
            cursorY = if (relative) cursorY + y else y
            Input.nativeSendCursorPos(cursorX,cursorY)
        }, ::updatePad)
        devices.start()
        game.holder.addCallback(this)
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
                devices.mouse(copy)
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
        remotePad.clear()
        remoteSticks.clear()
        touchPad.fill(false)
        touchAxes.fill(0f)
        if (::devices.isInitialized) devices.reset()
        held.toMap().forEach { (code, owners) -> owners.toList().forEach { key(code, false, it) } }
        aiming = false
        clicking = false
        controls.evaluateJavascript("window.releaseControls?.()", null)
    }

    private inner class ControlBridge(private val instance: String?) {
        // Pin the namespace before loading the WebView. Never accept a storage key from JS.
        private val layoutKey = if (instance == null) "layouts" else "layouts.instance.$instance"
        private val prefs = getSharedPreferences("game-layouts", MODE_PRIVATE)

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
                if (code != -1 || !clicking) key(code, down)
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

    private fun move(phase: Int, x: Float, y: Float) {
        if (phase == 0) {
            aiming = true
            lastX = x; lastY = y
        }
        if (!aiming) return
        if (Input.grabbed) { cursorX += x-lastX; cursorY += y-lastY }
        else { cursorX=x; cursorY=y }
        lastX=x; lastY=y
        Input.nativeSendCursorPos(cursorX,cursorY)
        if (phase == 0 && !Input.grabbed && -1 !in held) {
            clicking = true
            key(-1,true)
        }
        if (phase == 2) {
            if (clicking) key(-1,false)
            clicking = false
            aiming = false
        }
    }
    private fun touch(e: MotionEvent): Boolean {
        if (!started) return true
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> move(0, e.x, e.y)
            MotionEvent.ACTION_MOVE -> move(1, e.x, e.y)
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> move(2, e.x, e.y)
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
                4 -> panel?.toggle()
                3 -> AlertDialog.Builder(this).setMessage("强制退出会丢失未保存的进度，确定退出？")
                    .setNegativeButton("取消",null).setPositiveButton("退出") { _,_-> finishGame(1,"Game stopped") }.show()
            }
        }.show()
    }
    override fun surfaceCreated(holder: SurfaceHolder) {}
    override fun surfaceDestroyed(holder: SurfaceHolder) {
        SdlBridge.detach()
        if(started) JREUtils.releaseBridgeWindow()
    }
    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (started) {
            SdlBridge.attach(this, frame, holder.surface, width, height)
            JREUtils.setupBridgeWindow(holder.surface)
            Input.nativeSendScreenSize(width,height)
            return
        }
        System.loadLibrary("pojavexec")
        System.loadLibrary("lunajvm")
        SdlBridge.attach(this, frame, holder.surface, width, height)
        Input.dpi = resources.displayMetrics.densityDpi.toFloat()
        buttons = Input.nativeCreateGamepadButtonBuffer()
        axes = Input.nativeCreateGamepadAxisBuffer().order(java.nio.ByteOrder.nativeOrder()).asFloatBuffer()
        updatePad()
        Input.nativeSetUseInputStackQueue(true)
        JREUtils.setupBridgeWindow(holder.surface)
        started = true
        thread(name="LunaGame") {
            try { launch(width,height) } catch (e: Throwable) {
                android.util.Log.e("LunaGame","Startup failed",e)
                finishGame(-1,e.message ?: "Game startup failed")
            }
        }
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
    private fun launch(width: Int,height: Int) {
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
        send(JSONObject().put("pid",Process.myPid()).put("renderer",renderer))
        val root = runtime()
        env["JAVA_HOME"] = root.path
        env["LD_LIBRARY_PATH"] = "$lib:$root/lib"
        env.forEach { (name,value) -> Os.setenv(name,value,true) }
        check(Input.prepare(directory)) { "Cannot prepare JVM. Check luna-game.log" }
        if (intent.getBooleanExtra("remote",false) && !revoked) {
            remote = GameRemote(game,instance,::remoteAction)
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
        val cp = File(root,"lwjgl/java/3.3.3").listFiles()!!.filter { it.extension=="jar" }.map { it.path } +
            request.getJSONArray("classpath").strings().filterNot { it.contains("/org/lwjgl/") }
        val args = listOf("java","-Xms128m","-Xmx640m","-XX:+UseSerialGC","-XX:TieredStopAtLevel=1","-XX:ActiveProcessorCount=2","-Djava.home=$root",
            "-Djava.io.tmpdir=$cacheDir","-Duser.home=$directory","-Duser.dir=$directory","-Djava.awt.headless=true",
            "-Djava.library.path=$lib:$root/lib","-Dorg.lwjgl.librarypath=$lib","-Dorg.lwjgl.system.allocator=system",
            "-Dorg.lwjgl.opengl.libname=$lib/$graphics","-Dorg.lwjgl.openal.libname=$lib/libopenal.so",
            "-Dglfwstub.windowWidth=$width","-Dglfwstub.windowHeight=$height","-cp",cp.joinToString(":"),request.getString("main")) +
            request.getJSONArray("arguments").strings() + listOf("--width",width.toString(),"--height",height.toString())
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
