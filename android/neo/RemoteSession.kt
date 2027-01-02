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
                        socket.soTimeout = 15000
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
            runCatching { socket.shutdownInput() }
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
                    else "仅在信任已连接的调试电脑时开启。允许通过 ADB 操作启动器、读写实例文件、读取启动器资源和日志、游戏画面、游戏声音和 Java 输入输出，以及调试启动器网页。30 分钟后或启动器关闭时失效。游戏中可按返回键停止。")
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
                    "file.list","file.stat","file.put","file.get" -> try {
                        transfer(host,client,request)
                    } catch (e: Exception) {
                        android.util.Log.w("LunaTransfer","Transfer refused",e)
                        client.line(JSONObject().put("error","文件操作失败，请检查路径、目标是否存在及游戏状态"))
                    }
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

// Binary transfers use the same approved local session as the game streams.
// The shared launcher tree is read-only. Ordinary edits stay on instance.file.*.
private fun transfer(host: Activity, socket: LocalSocket, request: JSONObject) {
    val upload = request.getString("op") == "file.put"
    val id = request.getString("instance")
    fun segment(s: String) = s.isNotEmpty() && !s.endsWith('.') && !s.endsWith(' ') &&
        s.none { it == '/' || it == '\\' || it == ':' || it.code < 32 }
    val launcher = java.io.File(host.filesDir.canonicalFile,"luna")
    val shared = id.isEmpty()
    val allowed = setOf("assets","catpacks","classic-appearance.json","icons","iconthemes",
        "libraries","logs","meta","metacache","themes","translations","vanilla-instances","webui")
    val root = if (shared) {
        require(!upload)
        launcher
    } else {
        require(segment(id))
        java.io.File(launcher,"instances/$id").also {
            require(java.io.File(it,"instance.cfg").isFile)
        }
    }
    require(root.isDirectory && root.canonicalFile == root.absoluteFile)
    val path = request.getString("path")
    val parts = if (path == ".") emptyList() else path.split('/')
    require(parts.all(::segment))
    if (shared && parts.isNotEmpty()) require(parts.first() in allowed)
    var file = root
    for (part in parts) {
        file = java.io.File(file,part)
        require(file.absoluteFile == file.canonicalFile)
    }
    fun info(entry: java.io.File) = JSONObject().put("name",entry.name)
        .put("isDir",entry.isDirectory).put("isFile",entry.isFile).put("size",entry.length())
    when (request.getString("op")) {
        "file.list" -> {
            val entries = org.json.JSONArray()
            for (child in requireNotNull(file.listFiles())) {
                if (shared && parts.isEmpty() && child.name !in allowed) continue
                if (!segment(child.name) || child.canonicalFile != child.absoluteFile) continue
                require(entries.length() < 4096)
                entries.put(info(child))
            }
            socket.line(JSONObject().put("entries",entries))
            return
        }
        "file.stat" -> {
            socket.line(info(file).put("exists",file.exists()))
            return
        }
    }
    require(parts.isNotEmpty())
    val digest = java.security.MessageDigest.getInstance("SHA-256")
    fun hash() = digest.digest().joinToString("") { "%02x".format(it) }
    if (!upload) {
        require(file.isFile)
        val fd = android.system.Os.open(file.path,android.system.OsConstants.O_RDONLY or android.system.OsConstants.O_NOFOLLOW or android.system.OsConstants.O_CLOEXEC,0)
        try {
            val size = android.system.Os.fstat(fd).st_size
            socket.line(JSONObject().put("size",size))
            val out = java.security.DigestOutputStream(socket.outputStream,digest)
            val count = java.io.FileInputStream(fd).copyTo(out,65536)
            check(count == size)
            socket.outputStream.write(hash().toByteArray())
        } finally { android.system.Os.close(fd) }
        return
    }
    fun stopped() = host.getSystemService(android.app.ActivityManager::class.java).runningAppProcesses
        ?.none { it.processName == host.packageName + ":game" } == true
    val size = request.getLong("size")
    require(size >= 0 && stopped() && !file.exists() && file.parentFile!!.isDirectory)
    val temp = java.io.File.createTempFile(".luna-transfer-", ".part",file.parentFile)
    try {
        socket.line(JSONObject().put("ready",true))
        val buffer = ByteArray(65536)
        var left = size
        java.io.FileOutputStream(temp).use { output ->
            while (left > 0) {
                val n = socket.inputStream.read(buffer,0,minOf(buffer.size.toLong(),left).toInt())
                check(n > 0)
                output.write(buffer,0,n)
                digest.update(buffer,0,n)
                left -= n
            }
            output.fd.sync()
        }
        val actual = hash()
        check(stopped() && actual == request.getString("sha256") && file.canonicalFile == file.absoluteFile)
        // Android may deny hard links. Reserve the name exclusively before
        // replacing our empty placeholder with the verified same-directory file.
        check(file.createNewFile())
        if (!temp.renameTo(file)) {
            file.delete()
            error("Could not publish upload")
        }
        socket.line(JSONObject().put("size",size).put("sha256",actual))
    } finally { temp.delete() }
}
