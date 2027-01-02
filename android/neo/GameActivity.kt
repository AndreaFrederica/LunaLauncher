package org.lunalauncher.neo

import android.app.Activity
import android.app.AlertDialog
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import androidx.core.graphics.PathParser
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
    private lateinit var controls: FrameLayout
    private lateinit var status: TextView
    private var started = false
    @Volatile private var enabled = true
    private val held = mutableSetOf<Int>()
    private var pointer = -1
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
        window.decorView.systemUiVisibility = 5894
        val frame = FrameLayout(this)
        val game = SurfaceView(this)
        frame.addView(game)
        controls = FrameLayout(this)
        frame.addView(controls)
        status = TextView(this).apply {
            text = "正在准备游戏运行环境…"
            gravity = Gravity.CENTER
            setTextColor(Color.WHITE)
            setBackgroundColor(0x99000000.toInt())
        }
        frame.addView(status,FrameLayout.LayoutParams(-1,dp(40),Gravity.CENTER))
        game.setOnTouchListener { _, e -> touch(e) }
        game.holder.addCallback(this)
        setContentView(frame)
    }
    private fun dp(size: Int) = (resources.displayMetrics.density * size).toInt()
    private fun key(code: Int, down: Boolean) {
        if (!(if (down) held.add(code) else held.remove(code))) return
        if (code < 0) Input.nativeSendMouseButton(-code-1, if(down) 1 else 0, 0)
        else Input.nativeSendKey(code, 0, if(down) 1 else 0, 0)
    }
    private fun reset() {
        held.toList().forEach { key(it,false) }
        pointer = -1
    }
    private enum class ActionIcon(val description: String, val outline: String) {
        JUMP("跳跃", "M5 10 L12 3 L19 10 M12 4 V17 M5 21 H19"),
        SNEAK("潜行", "M14 5 a2.5 2.5 0 1 0 5 0 a2.5 2.5 0 1 0 -5 0 M12 8 L5 14 L14 15 L10 21 H15 M11 9 L15 13 H21 M5 14 L3 20 H6"),
        ATTACK("攻击", "M8 14 L17 3 L21 3 L21 7 L10 16 M5 12 L12 19 M8 16 L3 21 M2 19 L5 22"),
        USE("使用", "M8 13 V4 a1.5 1.5 0 0 1 3 0 V10 V3 a1.5 1.5 0 0 1 3 0 V10 V5 a1.5 1.5 0 0 1 3 0 V11 V8 a1.5 1.5 0 0 1 3 0 V15 Q20 22 13 22 Q9 22 6 17 L3 12 Q3 9 6 11 Z");

        val path: Path = requireNotNull(PathParser.createPathFromPathData(outline))
    }

    private inner class IconButton(private val icon: ActionIcon) : View(this@GameActivity) {
        private val stroke = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            style = Paint.Style.STROKE
            strokeWidth = 1.8f
            strokeCap = Paint.Cap.ROUND
            strokeJoin = Paint.Join.ROUND
        }

        override fun onDraw(canvas: Canvas) {
            canvas.save()
            val scale = width / 38f
            canvas.translate(width / 2f - 12 * scale, height / 2f - 12 * scale)
            canvas.scale(scale, scale)
            canvas.drawPath(icon.path, stroke)
            canvas.restore()
        }
    }

    private fun button(label: String, code: Int, x: Int, y: Int, right: Boolean = false, top: Boolean = false,
                       icon: ActionIcon? = null) {
        val view = if (icon != null) IconButton(icon) else TextView(this).apply {
            text = label
            textSize = 15f
            gravity = Gravity.CENTER
            setTextColor(Color.WHITE)
        }
        view.apply {
            contentDescription = icon?.description ?: label
            setBackgroundColor(0x770e1624)
            setOnTouchListener { v,e ->
                when(e.actionMasked) {
                    MotionEvent.ACTION_DOWN -> { key(code,true); v.setBackgroundColor(0xaa367bba.toInt()) }
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> { key(code,false); v.setBackgroundColor(0x770e1624) }
                }
                true
            }
        }
        val layout = FrameLayout.LayoutParams(dp(44),dp(44),
            (if(right) Gravity.RIGHT else Gravity.LEFT) or (if(top) Gravity.TOP else Gravity.BOTTOM))
        layout.setMargins(dp(x),dp(y),dp(x),dp(y))
        controls.addView(view, layout)
    }
    private fun touch(e: MotionEvent): Boolean {
        if (!started) return true
        val i = e.actionIndex
        if (e.actionMasked == MotionEvent.ACTION_CANCEL) { reset(); return true }
        if (e.actionMasked == MotionEvent.ACTION_DOWN) {
            pointer = e.getPointerId(i)
            lastX = e.x; lastY = e.y
        }
        val p = e.findPointerIndex(pointer)
        if (p < 0) return true
        val x = e.getX(p); val y = e.getY(p)
        if (Input.grabbed) { cursorX += x-lastX; cursorY += y-lastY }
        else { cursorX=x; cursorY=y }
        lastX=x; lastY=y
        Input.nativeSendCursorPos(cursorX,cursorY)
        if (e.actionMasked == MotionEvent.ACTION_DOWN && !Input.grabbed) key(-1,true)
        if ((e.actionMasked == MotionEvent.ACTION_UP || e.actionMasked == MotionEvent.ACTION_POINTER_UP) && i==p) {
            key(-1,false); pointer=-1
        }
        return true
    }
    override fun onDestroy() {
        unbindService(owner)
        super.onDestroy()
        if (isFinishing) finishGame(1, "Game window closed")
    }
    override fun onPause() { reset(); super.onPause() }
    @Deprecated("Used before API 33")
    override fun onBackPressed() = gameMenu()
    private fun gameMenu() {
        AlertDialog.Builder(this).setItems(arrayOf(if(enabled) "隐藏按键" else "显示按键", "发送 Esc", "退出游戏")) { _, choice ->
            when(choice) {
                0 -> { reset(); enabled=!enabled; controls.visibility=if(enabled) View.VISIBLE else View.GONE }
                1 -> if(started) { key(256,true); key(256,false) }
                2 -> AlertDialog.Builder(this).setMessage("强制退出会丢失未保存的进度，确定退出？")
                    .setNegativeButton("取消",null).setPositiveButton("退出") { _,_-> finishGame(1,"Game stopped") }.show()
            }
        }.show()
    }
    override fun surfaceCreated(holder: SurfaceHolder) {}
    override fun surfaceDestroyed(holder: SurfaceHolder) { if(started) JREUtils.releaseBridgeWindow() }
    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (started) {
            JREUtils.setupBridgeWindow(holder.surface)
            Input.nativeSendScreenSize(width,height)
            return
        }
        System.loadLibrary("pojavexec")
        System.loadLibrary("lunajvm")
        Input.dpi = resources.displayMetrics.densityDpi.toFloat()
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
        fun option(name: String): String {
            val local = prefs.optJSONObject("android.game.instance."+request.getString("instance"))?.optString(name)
            return local?.takeIf { it.isNotEmpty() && it!="inherit" } ?: prefs.optJSONObject("android.game")?.optString(name).orEmpty()
        }
        enabled = option("overlay")!="off"
        val krypton = option("renderer")=="krypton"
        val renderer = if(krypton) "Krypton" else "Holy GL4ES"
        send(JSONObject().put("pid",Process.myPid()).put("renderer",renderer))
        val root = runtime()
        val lib = applicationInfo.nativeLibraryDir
        val graphics = if(krypton) "libng_gl4es.so" else "libgl4es_114.so"
        val directory = request.getString("directory")

        mapOf("JAVA_HOME" to root.path,"HOME" to directory,"TMPDIR" to cacheDir.path,
            "POJAV_NATIVEDIR" to lib,"LD_LIBRARY_PATH" to "$lib:$root/lib",
            "LIBGL_ES" to "2", "FORCE_VSYNC" to "false", "LIBGL_MIPMAP" to "3",
            "LIBGL_NOERROR" to "1", "LIBGL_NORMALIZE" to "1", "LIBGL_NOINTOVLHACK" to "1",
            "AMETHYST_RENDERER" to "opengles2", "POJAVEXEC_EGL" to "libEGL.so"
        ).forEach { (name,value) -> Os.setenv(name,value,true) }
        check(Input.prepare(directory)) { "Cannot prepare JVM. Check luna-game.log" }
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
            status.visibility=View.GONE
            button("W",87,64,68); button("A",65,14,18); button("S",83,64,18); button("D",68,114,18)
            button("",32,18,18,true, icon = ActionIcon.JUMP); button("",340,68,18,true, icon = ActionIcon.SNEAK)
            button("",-1,18,68,true, icon = ActionIcon.ATTACK); button("",-2,68,68,true, icon = ActionIcon.USE)
            button("Esc",256,14,10,false,true); button("E",69,64,10,false,true)
            controls.visibility=if(enabled) View.VISIBLE else View.GONE
        }
        finishGame(LunaActivity.nativeLaunchJvm(root.path,args.toTypedArray()))
    }
}
