package com.critical.vexaemulator.x11

import android.view.KeyEvent
import android.view.View
import com.critical.vexaemulator.input.XKeys
import com.critical.vexaemulator.input.guestKeyPlan
import java.io.File

/** The screen and the input of a Windows game, as GameActivity sees them: an X server or winevexa.drv. */
interface GameSession {
    val view: View

    /** The game may start. */
    val rendererReady: Boolean

    fun start(rootfs: File)

    fun release()

    /** An Android key code. */
    fun key(
        keyCode: Int,
        down: Boolean,
    )

    /** The mouse, moved this far by the on-screen pad or a stick. */
    fun move(
        dx: Float,
        dy: Float,
    )

    fun button(
        button: Int,
        down: Boolean,
    )

    fun typeText(text: String)

    fun escape() {
        key(KeyEvent.KEYCODE_BACK, true)
        key(KeyEvent.KEYCODE_BACK, false)
    }

    fun typeChar(ch: Char) {
        val plan = guestKeyPlan(ch)
        if (plan == null || plan.keysym >= 0x01000000) {
            typeText(ch.toString())
            return
        }
        if (plan.shift) setKeysym(XKeys.SHIFT_L, true)
        tapKeysym(plan.keysym)
        if (plan.shift) setKeysym(XKeys.SHIFT_L, false)
    }

    fun tapKeysym(keysym: Int) {
        setKeysym(keysym, true)
        setKeysym(keysym, false)
    }

    fun setKeysym(
        keysym: Int,
        down: Boolean,
    ) {
        androidKeyCode(keysym)?.let { key(it, down) }
    }

    /**
     * On-screen pad records. Type 6 packs a relative delta in the high 16 bits.
     * Types 4 and 5 are button down and up. Wine does not read vexa-pointer.
     */
    fun pointer(
        type: Int,
        x: Int,
        y: Int,
        state: Int,
    ) {
        when (type) {
            6 -> {
                val dx = (x shr 16).toShort().toFloat()
                val dy = (y shr 16).toShort().toFloat()
                if (dx != 0f || dy != 0f) move(dx, dy)
            }
            4, 5 -> button((state ushr 24) and 0xff, type == 4)
            else -> Unit
        }
    }
}

private fun androidKeyCode(keysym: Int): Int? {
    if (keysym in XKeys.A..XKeys.Z) return KeyEvent.KEYCODE_A + (keysym - XKeys.A)
    if (keysym in 0x30..0x39) return KeyEvent.KEYCODE_0 + (keysym - 0x30)
    if (keysym in 0xffbe..0xffc9) return KeyEvent.KEYCODE_F1 + (keysym - 0xffbe)
    return when (keysym) {
        XKeys.SPACE -> KeyEvent.KEYCODE_SPACE
        XKeys.TAB -> KeyEvent.KEYCODE_TAB
        XKeys.RETURN -> KeyEvent.KEYCODE_ENTER
        XKeys.ESCAPE -> KeyEvent.KEYCODE_ESCAPE
        XKeys.LEFT -> KeyEvent.KEYCODE_DPAD_LEFT
        XKeys.UP -> KeyEvent.KEYCODE_DPAD_UP
        XKeys.RIGHT -> KeyEvent.KEYCODE_DPAD_RIGHT
        XKeys.DOWN -> KeyEvent.KEYCODE_DPAD_DOWN
        XKeys.SHIFT_L -> KeyEvent.KEYCODE_SHIFT_LEFT
        0xffe2 -> KeyEvent.KEYCODE_SHIFT_RIGHT
        XKeys.CONTROL_L -> KeyEvent.KEYCODE_CTRL_LEFT
        0xffe4 -> KeyEvent.KEYCODE_CTRL_RIGHT
        0xffe9 -> KeyEvent.KEYCODE_ALT_LEFT
        0xffea -> KeyEvent.KEYCODE_ALT_RIGHT
        0xff08 -> KeyEvent.KEYCODE_DEL
        0xffff -> KeyEvent.KEYCODE_FORWARD_DEL
        0x2d -> KeyEvent.KEYCODE_MINUS
        0x3d -> KeyEvent.KEYCODE_EQUALS
        0x5b -> KeyEvent.KEYCODE_LEFT_BRACKET
        0x5d -> KeyEvent.KEYCODE_RIGHT_BRACKET
        0x5c -> KeyEvent.KEYCODE_BACKSLASH
        0x3b -> KeyEvent.KEYCODE_SEMICOLON
        0x27 -> KeyEvent.KEYCODE_APOSTROPHE
        0x60 -> KeyEvent.KEYCODE_GRAVE
        0x2c -> KeyEvent.KEYCODE_COMMA
        0x2e -> KeyEvent.KEYCODE_PERIOD
        0x2f -> KeyEvent.KEYCODE_SLASH
        else -> null
    }
}
