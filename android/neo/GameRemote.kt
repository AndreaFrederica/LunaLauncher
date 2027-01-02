// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo

import android.graphics.Bitmap
import android.net.LocalSocket
import android.os.Handler
import android.os.Looper
import android.os.Process
import android.system.Os
import android.system.OsConstants
import android.util.Base64
import android.view.PixelCopy
import android.view.SurfaceView
import java.io.*
import java.util.concurrent.*
import kotlin.concurrent.thread
import org.json.JSONObject
import org.lwjgl.glfw.CallbackBridge as Input

// Tee the two process descriptors into the existing combined log. Never let
// a slow observer block the JVM. Each queue contains at most 64 x 8192 bytes.
private class OutputTap(number: Int) {
    private val readers = CopyOnWriteArraySet<ArrayBlockingQueue<ByteArray>>()
    private val history = ArrayDeque<ByteArray>()

    init {
        // ART's FileDescriptor.out/err can point to duplicate descriptors.
        // Open the same game log explicitly and append atomically from both pumps.
        val file = Os.open("luna-game.log", OsConstants.O_APPEND or OsConstants.O_WRONLY or
            OsConstants.O_NOFOLLOW or OsConstants.O_CLOEXEC, 0)
        val pipe = Os.pipe()
        Os.dup2(pipe[1],number)
        Os.close(pipe[1])
        thread(name="LunaOutput$number",isDaemon=true) {
            FileInputStream(pipe[0]).use { source ->
                val buffer = ByteArray(8192)
                while (true) {
                    val n = source.read(buffer)
                    if (n < 0) break
                    runCatching {
                        var offset = 0
                        while (offset < n) offset += Os.write(file,buffer,offset,n-offset)
                    }
                    val bytes = buffer.copyOf(n)
                    synchronized(history) {
                        if (history.size == 32) history.removeFirst()
                        history.addLast(bytes)
                        for (queue in readers) if (!queue.offer(bytes)) readers.remove(queue)
                    }
                }
            }
        }
    }

    fun stream(socket: LocalSocket) {
        val queue = ArrayBlockingQueue<ByteArray>(64)
        synchronized(history) {
            queue.addAll(history)
            readers.add(queue)
        }
        try {
            while (queue in readers) {
                val data = queue.poll(1,TimeUnit.SECONDS)
                // Heartbeats let the gateway notice disconnected subscribers even during silence.
                socket.line(JSONObject().put("bytes",if (data == null) "" else Base64.encodeToString(data,Base64.NO_WRAP)))
            }
        } finally { readers.remove(queue) }
    }
}

internal class GameRemote(private val view: SurfaceView, private val instance: String,
                         private val action: (JSONObject,Boolean,Int) -> Unit) : Closeable {
    private val handler = Handler(Looper.getMainLooper())
    private val input = Os.pipe()
    private val stdout = OutputTap(1)
    private val stderr = OutputTap(2)
    @Volatile private var closed = false
    private val endpoint: RemoteEndpoint
    private val snapshot = Semaphore(1)
    private val streaming = Semaphore(1)

    init {
        Os.dup2(input[0],0)
        Os.close(input[0])
        Os.fcntlInt(input[1],OsConstants.F_SETFL,OsConstants.O_NONBLOCK)
        endpoint = RemoteEndpoint(false,::serve)
    }

    private fun <T> ui(block: () -> T): T {
        val task = FutureTask(Callable { block() })
        handler.post(task)
        try { return task.get(3,TimeUnit.SECONDS) }
        finally { task.cancel(false) }
    }

    private fun capture(socket: LocalSocket, video: Boolean, fps: Int) {
        val capturing = if (video) streaming else snapshot
        check(capturing.tryAcquire())
        try {
            do {
                val start = android.os.SystemClock.elapsedRealtime()
                val (w,h) = ui {
                    check(view.isShown && view.hasWindowFocus())
                    view.width to view.height
                }
                val scale = minOf(1f,960f / w)
                val frame = Bitmap.createBitmap((w*scale).toInt(),(h*scale).toInt(),Bitmap.Config.ARGB_8888)
                val result = CompletableFuture<Int>()
                PixelCopy.request(view, frame, { result.complete(it) }, handler)
                check(result.get(3,TimeUnit.SECONDS) == PixelCopy.SUCCESS)
                check(!closed)
                // EGL surfaces can have zero alpha even when the RGB image is valid.
                frame.setHasAlpha(false)
                val format = Bitmap.CompressFormat.JPEG
                try { check(frame.compress(format,if (video) 75 else 95,socket.outputStream)) }
                finally { frame.recycle() }
                if (video) Thread.sleep(maxOf(1,1000L/fps - (android.os.SystemClock.elapsedRealtime()-start)))
            } while (video && !closed)
        } finally { capturing.release() }
    }

    private fun serve(socket: LocalSocket, request: JSONObject) {
        val op = request.getString("op")
        if (closed || instance != request.optString("instance") || request.optInt("pid") != Process.myPid()) {
            socket.line(JSONObject().put("error","Game session changed"))
            return
        }
        val status = ui {
            JSONObject().put("pid",Process.myPid()).put("instance",instance)
                .put("width",view.width).put("height",view.height).put("grabbed",Input.grabbed)
                .put("focused",view.hasWindowFocus())
        }
        when(op) {
            "stdout","stderr" -> {
                socket.line(status)
                (if (op == "stdout") stdout else stderr).stream(socket)
            }
            "frame","video" -> {
                socket.line(status)
                capture(socket,op=="video",request.optInt("fps",8).coerceIn(1,15))
            }
            "state" -> socket.line(status)
            "stdin" -> {
                val data = Base64.decode(request.getString("bytes"),Base64.DEFAULT)
                require(data.size in 1..4096)
                val written = Os.write(input[1],data,0,data.size)
                socket.line(status.put("written",written))
            }
            "action" -> {
                val owner = System.identityHashCode(socket)
                val ms = request.optInt("ms",100).coerceIn(1,10000)
                try {
                    ui { check(!closed && view.hasWindowFocus()); action(request,true,owner) }
                    var left = ms
                    while (!closed && left > 0) {
                        Thread.sleep(minOf(left,40).toLong())
                        left -= 40
                    }
                } finally { ui { action(request,false,owner) } }
                socket.line(status.put("sent",true))
            }
        }
    }

    override fun close() {
        if (closed) return
        closed = true
        endpoint.close()
        Os.close(input[1])
    }
}
