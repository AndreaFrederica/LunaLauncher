package org.lunalauncher.neo

import android.content.ComponentName
import android.content.Intent
import android.content.ServiceConnection
import android.os.Binder
import android.os.Bundle
import android.os.IBinder
import android.system.Os
import android.app.Service
import android.view.View
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import org.qtproject.qt.android.QtNative
import org.qtproject.qt.android.QtServiceLoader

// Each runtime owns its own process and main loop. The Activity binding keeps
// Qt alive across WebView navigations, including the first setup wizard.
class MainActivity : TauriActivity() {
    private val handler = android.os.Handler(android.os.Looper.getMainLooper())
    private val remote by lazy { RemoteSession(this) }
    private var stopReceiver: android.content.BroadcastReceiver? = null
    private var gamePanelVisible = false
    private var launcherView: android.webkit.WebView? = null
    override fun onWebViewCreate(webView: android.webkit.WebView) {
        super.onWebViewCreate(webView)
        launcherView = webView
        android.webkit.WebView.setWebContentsDebuggingEnabled(false)
        webView.addJavascriptInterface(JavaRuntimes.Menu(this), "LunaJava")
        webView.addJavascriptInterface(remote,"LunaRemote")
        webView.addJavascriptInterface(object {
            @android.webkit.JavascriptInterface
            fun preview(spec: String): String {
                val metrics = android.util.DisplayMetrics()
                @Suppress("DEPRECATION")
                windowManager.defaultDisplay.getRealMetrics(metrics)
                val w = maxOf(metrics.widthPixels,metrics.heightPixels)
                val h = minOf(metrics.widthPixels,metrics.heightPixels)
                val d = GameDisplay.calculate(w,h,spec.take(64))
                return listOf(w,h,d.width,d.height,d.viewWidth,d.viewHeight,d.left,d.top).joinToString(",")
            }
        },"LunaDisplay")
    }
    private var previousSocket = -1L
    private val gameRequest = object : Runnable {
        override fun run() {
            val path = java.io.File(filesDir, "game.sock")
            val stamp = path.lastModified()
            if (stamp > 0 && stamp != previousSocket) {
                previousSocket = stamp
                gamePanelVisible = android.os.Build.VERSION.SDK_INT >= 27 &&
                    resources.configuration.smallestScreenWidthDp >= 600
                startActivity(Intent(this@MainActivity, GameActivity::class.java)
                    .addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or Intent.FLAG_ACTIVITY_SINGLE_TOP)
                    .putExtra("remote",remote.active))
            }
            handler.postDelayed(this, 350)
        }
    }
    override fun onResume() {
        gamePanelVisible = false
        super.onResume()
        handler.post(gameRequest)
    }
    override fun onPause() {
        handler.removeCallbacks(gameRequest)
        super.onPause()
        // Wry pauses its WebView even when a floating game leaves the launcher visible.
        if (gamePanelVisible) launcherView?.onResume()
    }
    override fun onStart() {
        super.onStart()
        if (gamePanelVisible) launcherView?.onResume()
    }
    override fun onStop() {
        if (gamePanelVisible) launcherView?.onPause()
        super.onStop()
    }
    private var bound = false
    private val backend = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName, service: IBinder) {}
        override fun onServiceDisconnected(name: ComponentName) {}
        override fun onBindingDied(name: ComponentName) {
            if (bound && !isFinishing && !isDestroyed) {
                unbindService(this)
                bound = bindService(Intent(this@MainActivity, LauncherService::class.java), this, BIND_AUTO_CREATE)
            }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Launching from the icon with the game on top must resume the existing
        // task, not accept its socket in a second activity.
        if (!isTaskRoot && intent.action == Intent.ACTION_MAIN && intent.hasCategory(Intent.CATEGORY_LAUNCHER)) {
            finish()
            return
        }
        stopReceiver = stopReceiver { if (remote.active) remote.close() }
        // Android 15+ draws edge-to-edge. Keep the entire WebView (including
        // fixed Quasar dialogs) inside the bars, cutout and soft keyboard.
        val content = findViewById<View>(android.R.id.content)
        content.setBackgroundColor(android.graphics.Color.rgb(24, 25, 30))
        androidx.core.view.WindowCompat.getInsetsController(window, content).isAppearanceLightStatusBars = false
        ViewCompat.setOnApplyWindowInsetsListener(content) { view, insets ->
            val safe = insets.getInsets(WindowInsetsCompat.Type.systemBars() or
                WindowInsetsCompat.Type.displayCutout() or WindowInsetsCompat.Type.ime())
            view.setPadding(safe.left, safe.top, safe.right, safe.bottom)
            WindowInsetsCompat.CONSUMED
        }
        ViewCompat.requestApplyInsets(content)
        bound = bindService(Intent(this, LauncherService::class.java), backend, BIND_AUTO_CREATE)
        check(bound) { "Could not bind Luna Qt service" }
    }

    override fun onDestroy() {
        stopReceiver?.let { unregisterReceiver(it) }
        remote.close()
        if (bound) {
            unbindService(backend)
            bound = false
        }
        super.onDestroy()
    }
}

class LauncherService : Service() {
    companion object {
        private var manager: android.app.ActivityManager? = null
        @JvmStatic fun gameExitCode(pid: Int, since: Long): Int {
            if (android.os.Build.VERSION.SDK_INT < 30) return -1
            val info = runCatching { manager?.getHistoricalProcessExitReasons(null, pid, 1)?.firstOrNull() }.getOrNull()
            if (info == null || info.timestamp < since || !info.processName.endsWith(":game")) return -2
            if (info.reason == android.app.ApplicationExitInfo.REASON_EXIT_SELF) return info.status
            // Android can publish a provisional death reason before the wait status arrives.
            // Ask AndroidGameLaunch to poll again without blocking the Qt event loop.
            android.util.Log.i("LunaGame", "Exit pid=$pid reason=${info.reason} status=${info.status}")
            return if (System.currentTimeMillis() - info.timestamp in 0L..950L) -2 else -1
        }
    }
    private val token = Binder()

    override fun onCreate() {
        super.onCreate()
        manager = getSystemService(android.app.ActivityManager::class.java)
        java.io.File(filesDir, "game.sock").delete()
        Os.setenv("LUNA_ANDROID_FILES", filesDir.absolutePath, true)
        Os.setenv("LUNA_ANDROID_LIBS", applicationInfo.nativeLibraryDir, true)
        Os.setenv("QT_QPA_PLATFORM", "lunaservice", true)
        Os.setenv("QT_QPA_FONTDIR", "/system/fonts", true)
        Os.setenv("ANDROID_OPENSSL_SUFFIX", "_3", true)
        QtNative.setService(this)
        val loader = QtServiceLoader(this)
        loader.loadQtLibraries()
        // Qt 6.7's synchronous service bootstrap holds the activity mutex while
        // waiting for QCoreApplication. QApplication needs it during QPA setup.
        // Publish readiness only through the socket after the models are ready.
        Thread({
            check(QtNative.startQtAndroidPlugin(loader.mainLibraryPath + " --mcp"))
            QtNative.setStarted(true)
            QtNative.startQtApplication()
        }, "LunaQtMain").start()
    }

    override fun onDestroy() {
        QtNative.quitQtCoreApplication()
        super.onDestroy()
        // Let Application run aboutToQuit and flush settings before the
        // dedicated process exits. Qt releases its main thread on termination.
        Thread({ QtNative.terminateQt() }, "LunaQtShutdown").start()
    }

    // The binder owns only the service lifetime. Data uses the private MCP socket.
    override fun onBind(intent: Intent): IBinder = token
}
