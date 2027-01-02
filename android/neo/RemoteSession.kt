// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo

import android.app.Activity
import android.app.AlertDialog
import android.net.LocalServerSocket
import android.net.LocalSocket
import android.net.LocalSocketAddress
import android.os.Handler
import android.os.Looper
import android.os.Process
import android.webkit.JavascriptInterface
import android.webkit.WebView
import android.widget.Toast
import java.io.Closeable
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Semaphore
import kotlin.concurrent.thread
import org.json.JSONObject

private const val HOST = "org.lunalauncher.neo.control"
private const val GAME = "org.lunalauncher.neo.control.game"

// The external endpoint exists only during a locally approved session.
// The game endpoint accepts the launcher UID only, never an ADB connection.
internal class RemoteEndpoint(private val host: Boolean,
                             private val serve: (LocalSocket, JSONObject) -> Unit) : Closeable {
    private val server = LocalServerSocket(if (host) HOST else GAME)
    private val clients = ConcurrentHashMap.newKeySet<LocalSocket>()
    private val permits = Semaphore(12)
    @Volatile private var closed = false

    init {
        thread(name="LunaRemoteAccept", isDaemon=true) {
            while (!closed) {
                val socket = runCatching { server.accept() }.getOrNull() ?: break
                val uid = runCatching { socket.peerCredentials.uid }.getOrNull()
                if (closed || (if (host) uid != 2000 && uid != 0 else uid != Process.myUid()) ||
                    !permits.tryAcquire()) {
                    socket.close()
                    continue
                }
                clients.add(socket)
                thread(name="LunaRemoteClient", isDaemon=true) {
                    try {
                        socket.soTimeout = 5000
                        val bytes = java.io.ByteArrayOutputStream()
                        val input = socket.inputStream.buffered()
                        while (true) {
                            val b = input.read()
                            if (b == 10) break
                            require(b >= 0 && bytes.size() < 16384)
                            bytes.write(b)
                        }
                        if (!closed) serve(socket, JSONObject(bytes.toString("UTF-8")))
                    } catch (_: Exception) {
                        // Closing the local session interrupts outstanding reads and writes.
                    } finally {
                        clients.remove(socket)
                        runCatching { socket.close() }
                        permits.release()
                    }
                }
            }
        }
    }

    override fun close() {
        closed = true
        runCatching { android.system.Os.shutdown(server.fileDescriptor, android.system.OsConstants.SHUT_RDWR) }
        runCatching { server.close() }
        for (socket in clients) {
            runCatching { socket.shutdownOutput() }
            runCatching { socket.close() }
        }
    }
}

internal fun LocalSocket.line(data: JSONObject) {
    outputStream.write((data.toString()+"\n").toByteArray())
}

internal class RemoteSession(private val host: Activity) : Closeable {
    private val handler = Handler(Looper.getMainLooper())
    private var endpoint: RemoteEndpoint? = null
    private var dialog: AlertDialog? = null
    val active get() = endpoint != null
    private val expire = Runnable { close() }

    @JavascriptInterface fun manage() {
        host.runOnUiThread {
            if (!host.hasWindowFocus() || dialog?.isShowing == true) return@runOnUiThread
            val active = endpoint != null
            dialog = AlertDialog.Builder(host)
                .setTitle(if (active) "远程测试已开启" else "允许电脑控制 Luna？")
                .setMessage(if (active) "关闭将断开串流，已提交的任务会继续执行。"
                    else "仅在信任已连接的调试电脑时开启。允许通过 ADB 操作启动器、修改实例、读取画面和 Java 输入输出，以及调试启动器网页。30 分钟后或启动器关闭时失效。游戏中可按返回键停止。")
                .setNegativeButton("取消",null)
                .setPositiveButton(if (active) "关闭远控" else "允许 30 分钟") { _,_ ->
                    if (active) close() else enable()
                }.show()
        }
    }

    private fun enable() {
        if (endpoint != null) return
        runCatching {
            endpoint = RemoteEndpoint(true) { client, request ->
                when (request.getString("op")) {
                    "check" -> client.line(JSONObject().put("enabled",true).put("pid",Process.myPid()))
                    else -> LocalSocket().use { game ->
                        game.connect(LocalSocketAddress(GAME))
                        check(game.peerCredentials.uid == Process.myUid())
                        game.line(request)
                        game.inputStream.copyTo(client.outputStream, 65536)
                    }
                }
            }
            WebView.setWebContentsDebuggingEnabled(true)
            handler.postDelayed(expire, 30 * 60 * 1000L)
            Toast.makeText(host,"远程测试已开启 · 30 分钟",Toast.LENGTH_LONG).show()
        }.onFailure {
            close()
            Toast.makeText(host,"无法开启远程测试",Toast.LENGTH_LONG).show()
        }
    }

    override fun close() {
        handler.removeCallbacks(expire)
        WebView.setWebContentsDebuggingEnabled(false)
        if (active) host.sendBroadcast(android.content.Intent(STOP_REMOTE).setPackage(host.packageName))
        endpoint?.close()
        endpoint = null
    }
}

internal const val STOP_REMOTE = "org.lunalauncher.neo.STOP_REMOTE"

internal fun Activity.stopReceiver(stop: () -> Unit): android.content.BroadcastReceiver {
    val receiver = object : android.content.BroadcastReceiver() {
        override fun onReceive(context: android.content.Context, intent: android.content.Intent) = stop()
    }
    androidx.core.content.ContextCompat.registerReceiver(this,receiver,
        android.content.IntentFilter(STOP_REMOTE), androidx.core.content.ContextCompat.RECEIVER_NOT_EXPORTED)
    return receiver
}

// The game is a different foreground process. Bind the controller's process
// while it serves the session so Android does not freeze it behind the game.
class RemoteHostService : android.app.Service() {
    private val binder = android.os.Binder()
    override fun onBind(intent: android.content.Intent) = binder
}
