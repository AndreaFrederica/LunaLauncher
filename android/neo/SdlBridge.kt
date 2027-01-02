package org.lunalauncher.neo

import android.app.Activity
import android.view.*
import org.libsdl.app.*
import org.lwjgl.glfw.CallbackBridge

// FCL's ZalithLauncher2 external surface contract. GLFW owns video and text input.
object SdlBridge {
    private var ready = false
    private var surface: SDLSurface? = null
    @JvmStatic fun getSdlEnabled() = false
    @JvmStatic fun getSdlImeAutoShowEnabled() = false
    @JvmStatic fun setNativeTextInputActive(active: Boolean) = false
    @JvmStatic private external fun initGamepads(): Int

    fun attach(host: Activity, layout: ViewGroup, target: Surface, width: Int, height: Int) {
        CallbackBridge.windowWidth = width
        CallbackBridge.windowHeight = height
        if (ready) {
            SDLSurface.setNativeSurface(target)
            surface?.nativeResize(width, height)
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
            ready = true
            android.util.Log.i("LunaGame", "SDL $version gamepads ready, GLFW video $width x $height")
        }.onFailure { android.util.Log.w("LunaGame", "SDL unavailable, using GLFW", it) }
    }

    fun detach() {
        if (ready) SDLSurface.clearNativeSurface()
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
