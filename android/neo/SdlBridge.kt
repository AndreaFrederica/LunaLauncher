package org.lunalauncher.neo

import android.app.Activity
import android.view.*
import org.libsdl.app.*
import org.lwjgl.glfw.CallbackBridge

// FCL's ZalithLauncher2 external surface contract. GLFW owns video unless the loader uses SDL.
object SdlBridge {
    private var ready = false
    private var surface: SDLSurface? = null
    @Volatile private var video = false
    private var attached = false
    @JvmStatic fun getSdlEnabled() = video

    // The first surface arrives before the socket tells us which loader was selected.
    // Replay its lifecycle on the UI thread before Foundation calls SDL_Init(VIDEO).
    fun enableVideo(holder: SurfaceHolder, width: Int, height: Int) {
        check(ready && attached && holder.surface.isValid) { "SDL video requires an initialized Android surface" }
        if (video) return
        video = true
        surface!!.surfaceCreated(holder)
        surface!!.surfaceChanged(holder, 0, width, height)
    }
    @JvmStatic fun getSdlImeAutoShowEnabled() = false
    @JvmStatic fun setNativeTextInputActive(active: Boolean) = false
    @JvmStatic private external fun initGamepads(): Int

    fun attach(host: Activity, layout: ViewGroup, holder: SurfaceHolder, width: Int, height: Int) {
        val target = holder.surface
        CallbackBridge.windowWidth = width
        CallbackBridge.windowHeight = height
        if (ready) {
            if (!video || !attached || SDLSurface.getNativeSurface() !== target)
                SDLSurface.setNativeSurface(target)
            if (video && !attached) surface?.surfaceCreated(holder)
            attached = true
            surface?.nativeResize(width, height)
            if (video) surface?.surfaceChanged(holder, 0, width, height)
            return
        }
        runCatching {
            System.loadLibrary("SDL3")
            SDL.setupJNI()
            SDL.initialize()
            SDL.setContext(host)
            val view = SDLSurface(host)
            SDLActivity.externalInitialize(view, layout, target)
            val version = initGamepads()
            check(version > 0) { "SDL gamepad initialization failed" }
            view.nativeResize(width, height)
            surface = view
            attached = true
            ready = true
            android.util.Log.i("LunaGame", "SDL $version gamepads ready, GLFW video $width x $height")
        }.onFailure { android.util.Log.w("LunaGame", "SDL unavailable, using GLFW", it) }
    }

    fun detach() {
        if (video && attached) surface?.surfaceDestroyed()
        attached = false
        if (ready) SDLSurface.clearNativeSurface()
    }

    @JvmStatic private external fun relativeMouse(): Boolean
    fun grabbed() = if (video) relativeMouse() else CallbackBridge.grabbed

    fun cursor(x: Float, y: Float, relative: Boolean) {
        if (video) SDLActivity.onNativeMouse(mouseButtons, MotionEvent.ACTION_MOVE, x, y, relative)
    }

    private var mouseButtons = 0
    fun button(code: Int, down: Boolean, x: Float, y: Float) {
        if (!video) return
        if (code < 0) {
            val action = if (down) MotionEvent.ACTION_DOWN else MotionEvent.ACTION_UP
            // SDL compares the full Android button mask with the previous event.
            val mask = when (code) {
                -4 -> MotionEvent.BUTTON_FORWARD
                -5 -> MotionEvent.BUTTON_BACK
                else -> 1 shl (-code - 1)
            }
            mouseButtons = if (down) mouseButtons or mask else mouseButtons and mask.inv()
            SDLActivity.onNativeMouse(mouseButtons, action, x, y, false)
        } else {
            val key = GameDevices.androidKey(code) ?: return
            if (down) SDLActivity.onNativeKeyDown(key) else SDLActivity.onNativeKeyUp(key)
        }
    }

    fun key(event: KeyEvent) {
        if (!ready || !SDLControllerManager.isDeviceSDLJoystick(event.deviceId)) return
        when (event.action) {
            KeyEvent.ACTION_DOWN -> SDLControllerManager.onNativePadDown(event.deviceId, event.keyCode, event.scanCode)
            KeyEvent.ACTION_UP -> SDLControllerManager.onNativePadUp(event.deviceId, event.keyCode, event.scanCode)
        }
    }

    fun motion(event: MotionEvent) {
        if (ready && event.isFromSource(InputDevice.SOURCE_JOYSTICK))
            SDLControllerManager.handleJoystickMotionEvent(event)
    }
}
