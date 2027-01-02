// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo

import android.content.Context
import android.hardware.input.InputManager
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import org.lwjgl.glfw.CallbackBridge as Input
import kotlin.math.abs

/** Android hardware input for the game process. Touch and hardware own separate held states. */
internal class GameDevices(
    private val root: View,
    private val key: (Int, Boolean, Int, Int, Int) -> Unit,
    private val cursor: (Float, Float, Boolean) -> Unit,
    private val updatePad: () -> Unit
) : InputManager.InputDeviceListener {
    private val manager = root.context.getSystemService(Context.INPUT_SERVICE) as InputManager
    private val held = mutableMapOf<Int, MutableSet<Int>>()
    private val padKeys = mutableSetOf<Int>()
    private var padId: Int? = null
    private val hat = BooleanArray(4)
    val axes = floatArrayOf(0f,0f,0f,0f,-1f,-1f)
    private var mouseId: Int? = null
    private var mouseX = 0f
    private var mouseY = 0f
    private var mouseKnown = false
    private var capturing = false

    fun start() {
        manager.registerInputDeviceListener(this, null)
        Input.grabListener = Runnable { root.post { syncCapture() } }
    }

    fun stop() {
        Input.grabListener = null
        manager.unregisterInputDeviceListener(this)
    }

    override fun onInputDeviceAdded(id: Int) {}
    override fun onInputDeviceChanged(id: Int) {
        // Pointer capture reconfigures the same mouse as SOURCE_MOUSE_RELATIVE.
        if (manager.getInputDevice(id) == null) onInputDeviceRemoved(id)
    }
    override fun onInputDeviceRemoved(id: Int) {
        held.remove(id)?.forEach { key(it, false, id, 0, 0) }
        if (id == padId) clearPad()
        if (id == mouseId) {
            mouseId = null
            mouseKnown = false
            syncCapture()
        }
    }

    private fun clearPad() {
        padId = null
        padKeys.clear()
        hat.fill(false)
        axes.fill(0f)
        axes[4] = -1f
        axes[5] = -1f
        updatePad()
    }

    fun reset() {
        held.clear()
        mouseId = null
        mouseKnown = false
        syncCapture()
        clearPad()
    }

    private fun syncCapture() {
        val grab = mouseId != null && SdlBridge.grabbed() && root.hasWindowFocus()
        if (!grab && (capturing || root.hasPointerCapture())) root.releasePointerCapture()
        if (grab && !capturing) {
            root.requestFocus()
            root.requestPointerCapture()
        }
        capturing = grab
    }

    private fun emit(id: Int, code: Int, down: Boolean, scan: Int, mods: Int) {
        val keys = held.getOrPut(id) { mutableSetOf() }
        if (if (down) keys.add(code) else keys.remove(code)) key(code, down, id, scan, mods)
    }

    fun keyboard(e: KeyEvent): Boolean {
        if (e.action != KeyEvent.ACTION_DOWN && e.action != KeyEvent.ACTION_UP) return false
        val down = e.action == KeyEvent.ACTION_DOWN
        val code = e.keyCode
        if (e.isFromSource(InputDevice.SOURCE_GAMEPAD) || KeyEvent.isGamepadButton(code)
            || (e.isFromSource(InputDevice.SOURCE_DPAD) && e.device?.supportsSource(InputDevice.SOURCE_GAMEPAD) == true)) {
            val button = padMapping[code] ?: return false
            if (padId != null && padId != e.deviceId) clearPad()
            padId = e.deviceId
            if (down) padKeys.add(button) else padKeys.remove(button)
            updatePad()
            return true
        }
        val glfw = when (code) {
            in 29..54 -> 65 + code - 29 // A-Z
            in 7..16 -> 48 + code - 7 // 0-9
            in 131..142 -> 290 + code - 131 // F1-F12
            in 144..153 -> 320 + code - 144 // keypad
            else -> keyboardMapping[code] ?: return false
        }
        val mods = modifiers(e.metaState)
        if (down && e.repeatCount > 0) Input.nativeSendKey(glfw,e.scanCode,2,mods)
        else emit(e.deviceId,glfw,down,e.scanCode,mods)
        val char = e.unicodeChar
        if (down && !e.isCtrlPressed && !e.isMetaPressed && char in 32..65535 && char != 127) {
            if (SdlBridge.getSdlEnabled()) org.libsdl.app.SDLActivity.onNativeTextInput(char.toChar().toString())
            else { Input.nativeSendCharMods(char.toChar(), mods); Input.nativeSendChar(char.toChar()) }
        }
        return true
    }

    fun leaveViewport(id: Int) {
        if (mouseId != id) return
        mouseKnown = false
        // Composite devices can also own keyboard keys. Release only mouse buttons.
        for (code in -5..-1) emit(id,code,false,0,0)
    }

    fun mouse(e: MotionEvent, relative: Boolean = false): Boolean {
        if (!relative && !e.isFromSource(InputDevice.SOURCE_MOUSE)) return false
        val id = e.deviceId
        if (mouseId != id) mouseKnown = false
        mouseId = id
        syncCapture()
        val action = e.actionMasked
        if (action == MotionEvent.ACTION_CANCEL) { onInputDeviceRemoved(id); return true }
        if (action == MotionEvent.ACTION_SCROLL) {
            if (SdlBridge.getSdlEnabled()) org.libsdl.app.SDLActivity.onNativeMouse(0, action,
                e.getAxisValue(MotionEvent.AXIS_HSCROLL), e.getAxisValue(MotionEvent.AXIS_VSCROLL), false)
            Input.nativeSendScroll(e.getAxisValue(MotionEvent.AXIS_HSCROLL).toDouble(),
                e.getAxisValue(MotionEvent.AXIS_VSCROLL).toDouble())
            return true
        }
        if (action == MotionEvent.ACTION_HOVER_EXIT) return true
        if (relative) {
            if (action == MotionEvent.ACTION_MOVE && SdlBridge.grabbed()) {
                for (i in 0 until e.historySize) cursor(e.getHistoricalX(i),e.getHistoricalY(i),true)
                cursor(e.x,e.y,true)
            }
            mouseKnown = false
        } else {
            if (!SdlBridge.grabbed()) cursor(e.x,e.y,false)
            else if (mouseKnown) cursor(e.x-mouseX,e.y-mouseY,true)
            mouseX=e.x; mouseY=e.y; mouseKnown=true
        }
        var state = e.buttonState
        if (action == MotionEvent.ACTION_DOWN && state == 0) state = MotionEvent.BUTTON_PRIMARY
        for (i in 0..4) emit(id,-1-i,(state and (1 shl i)) != 0,0,modifiers(e.metaState))
        return true
    }

    fun pressed(index: Int) = index in padKeys || (index in 11..14 && hat[index-11])

    fun joystick(e: MotionEvent): Boolean {
        if (!e.isFromSource(InputDevice.SOURCE_JOYSTICK)) return false
        if (e.actionMasked == MotionEvent.ACTION_CANCEL) { clearPad(); return true }
        if (padId != null && padId != e.deviceId) clearPad()
        padId = e.deviceId
        val device = e.device
        fun range(axis: Int) = device?.getMotionRange(axis,e.source) ?: device?.getMotionRange(axis)
        fun read(axis: Int): Float {
            val v = e.getAxisValue(axis)
            return if (abs(v) <= (range(axis)?.flat ?: 0.05f)) 0f else v.coerceIn(-1f,1f)
        }
        fun trigger(axis: Int, fallback: Int): Float {
            val source = if (range(axis) != null) axis else fallback
            val bounds = range(source) ?: return -1f
            val raw = e.getAxisValue(source)
            if (bounds.range <= 0 || raw <= bounds.min + bounds.flat) return -1f
            return (2f*(raw-bounds.min)/bounds.range-1f).coerceIn(-1f,1f)
        }
        axes[0]=read(MotionEvent.AXIS_X)
        axes[1]=read(MotionEvent.AXIS_Y)
        axes[2]=read(if(range(MotionEvent.AXIS_Z)!=null) MotionEvent.AXIS_Z else MotionEvent.AXIS_RX)
        axes[3]=read(if(range(MotionEvent.AXIS_RZ)!=null) MotionEvent.AXIS_RZ else MotionEvent.AXIS_RY)
        axes[4]=trigger(MotionEvent.AXIS_LTRIGGER,MotionEvent.AXIS_BRAKE)
        axes[5]=trigger(MotionEvent.AXIS_RTRIGGER,MotionEvent.AXIS_GAS)
        val x=read(MotionEvent.AXIS_HAT_X); val y=read(MotionEvent.AXIS_HAT_Y)
        hat[0]=y < -.5f; hat[1]=x > .5f; hat[2]=y > .5f; hat[3]=x < -.5f
        updatePad()
        return true
    }

    companion object {
        private fun modifiers(meta: Int) =
            (if (meta and KeyEvent.META_SHIFT_ON != 0) 1 else 0) or
            (if (meta and KeyEvent.META_CTRL_ON != 0) 2 else 0) or
            (if (meta and KeyEvent.META_ALT_ON != 0) 4 else 0) or
            (if (meta and KeyEvent.META_META_ON != 0) 8 else 0)

        private val padMapping=mapOf(
            KeyEvent.KEYCODE_BUTTON_A to 0, KeyEvent.KEYCODE_BUTTON_B to 1,
            KeyEvent.KEYCODE_BUTTON_X to 2, KeyEvent.KEYCODE_BUTTON_Y to 3,
            KeyEvent.KEYCODE_BUTTON_L1 to 4, KeyEvent.KEYCODE_BUTTON_R1 to 5,
            KeyEvent.KEYCODE_BUTTON_SELECT to 6, KeyEvent.KEYCODE_BUTTON_START to 7,
            KeyEvent.KEYCODE_BUTTON_MODE to 8, KeyEvent.KEYCODE_BUTTON_THUMBL to 9,
            KeyEvent.KEYCODE_BUTTON_THUMBR to 10, KeyEvent.KEYCODE_DPAD_UP to 11,
            KeyEvent.KEYCODE_DPAD_RIGHT to 12, KeyEvent.KEYCODE_DPAD_DOWN to 13,
            KeyEvent.KEYCODE_DPAD_LEFT to 14, KeyEvent.KEYCODE_BUTTON_L2 to 15,
            KeyEvent.KEYCODE_BUTTON_R2 to 16)
        fun androidKey(glfw: Int): Int? = when (glfw) {
            in 65..90 -> KeyEvent.KEYCODE_A + glfw - 65
            in 48..57 -> KeyEvent.KEYCODE_0 + glfw - 48
            in 290..301 -> KeyEvent.KEYCODE_F1 + glfw - 290
            in 320..329 -> KeyEvent.KEYCODE_NUMPAD_0 + glfw - 320
            else -> keyboardMapping.entries.firstOrNull { it.value == glfw }?.key
        }
        private val keyboardMapping=mapOf(
            KeyEvent.KEYCODE_SPACE to 32, KeyEvent.KEYCODE_APOSTROPHE to 39, KeyEvent.KEYCODE_COMMA to 44,
            KeyEvent.KEYCODE_MINUS to 45, KeyEvent.KEYCODE_PERIOD to 46, KeyEvent.KEYCODE_SLASH to 47,
            KeyEvent.KEYCODE_SEMICOLON to 59, KeyEvent.KEYCODE_EQUALS to 61, KeyEvent.KEYCODE_LEFT_BRACKET to 91,
            KeyEvent.KEYCODE_BACKSLASH to 92, KeyEvent.KEYCODE_RIGHT_BRACKET to 93, KeyEvent.KEYCODE_GRAVE to 96,
            KeyEvent.KEYCODE_ESCAPE to 256, KeyEvent.KEYCODE_ENTER to 257, KeyEvent.KEYCODE_TAB to 258,
            KeyEvent.KEYCODE_DEL to 259, KeyEvent.KEYCODE_INSERT to 260, KeyEvent.KEYCODE_FORWARD_DEL to 261,
            KeyEvent.KEYCODE_DPAD_RIGHT to 262, KeyEvent.KEYCODE_DPAD_LEFT to 263,
            KeyEvent.KEYCODE_DPAD_DOWN to 264, KeyEvent.KEYCODE_DPAD_UP to 265,
            KeyEvent.KEYCODE_PAGE_UP to 266, KeyEvent.KEYCODE_PAGE_DOWN to 267,
            KeyEvent.KEYCODE_MOVE_HOME to 268, KeyEvent.KEYCODE_MOVE_END to 269,
            KeyEvent.KEYCODE_CAPS_LOCK to 280, KeyEvent.KEYCODE_SCROLL_LOCK to 281, KeyEvent.KEYCODE_NUM_LOCK to 282,
            KeyEvent.KEYCODE_SYSRQ to 283, KeyEvent.KEYCODE_BREAK to 284,
            KeyEvent.KEYCODE_NUMPAD_DOT to 330, KeyEvent.KEYCODE_NUMPAD_DIVIDE to 331,
            KeyEvent.KEYCODE_NUMPAD_MULTIPLY to 332, KeyEvent.KEYCODE_NUMPAD_SUBTRACT to 333,
            KeyEvent.KEYCODE_NUMPAD_ADD to 334, KeyEvent.KEYCODE_NUMPAD_ENTER to 335,
            KeyEvent.KEYCODE_SHIFT_LEFT to 340, KeyEvent.KEYCODE_CTRL_LEFT to 341,
            KeyEvent.KEYCODE_ALT_LEFT to 342, KeyEvent.KEYCODE_META_LEFT to 343,
            KeyEvent.KEYCODE_SHIFT_RIGHT to 344, KeyEvent.KEYCODE_CTRL_RIGHT to 345,
            KeyEvent.KEYCODE_ALT_RIGHT to 346, KeyEvent.KEYCODE_META_RIGHT to 347)
    }
}
