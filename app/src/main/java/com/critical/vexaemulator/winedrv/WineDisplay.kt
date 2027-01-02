package com.critical.vexaemulator.winedrv

import android.view.Surface

/** The app's end of Wine's winevexa.drv: shows its windows and sends it input (cpp/winedrv/compositor.cpp). */
internal class WineDisplay(private val onText: (String) -> Unit) {
    private var listener = -1

    /** False when this phone cannot show windows that way. */
    fun listen(path: String, width: Int, height: Int, rate: Int): Boolean {
        if (available && listener < 0) listener = nativeListen(path, width, height, rate)
        return listener >= 0
    }

    /** Returns only when nothing uses the old surface any more. */
    fun show(surface: Surface?, width: Int, height: Int, rate: Float, stretch: Boolean) {
        if (listener >= 0) nativeSetView(surface, width, height, rate, stretch)
    }

    fun move(dx: Float, dy: Float) { if (listener >= 0) nativeMove(dx, dy) }

    /** `first` when a finger comes down: the mouse did not travel there. */
    fun place(x: Float, y: Float, first: Boolean) { if (listener >= 0) nativePlace(x, y, first) }

    fun button(button: Int, down: Boolean) { if (listener >= 0) nativeButton(button, down) }

    fun wheel(delta: Int, horizontal: Boolean) { if (listener >= 0 && delta != 0) nativeWheel(delta, horizontal) }

    fun key(keyCode: Int, down: Boolean): Boolean = listener >= 0 && nativeKey(keyCode, down)

    fun text(ch: Char) { if (listener >= 0) nativeText(ch) }

    fun clipboard(text: String) { if (listener >= 0) nativeClipboard(text.toByteArray(Charsets.UTF_8)) }

    fun close() {
        if (listener < 0) return
        nativeSetView(null, 0, 0, 0f, false)
        nativeStop(listener)
        listener = -1
    }

    /** Called from native code, on a thread of its own. */
    @androidx.annotation.Keep
    private fun onClipboard(text: ByteArray) = onText(String(text, Charsets.UTF_8))

    private external fun nativeListen(path: String, width: Int, height: Int, rate: Int): Int
    private external fun nativeStop(listener: Int)
    private external fun nativeSetView(surface: Surface?, width: Int, height: Int, rate: Float, stretch: Boolean)
    private external fun nativeMove(dx: Float, dy: Float)
    private external fun nativePlace(x: Float, y: Float, first: Boolean)
    private external fun nativeButton(button: Int, down: Boolean)
    private external fun nativeWheel(delta: Int, horizontal: Boolean)
    private external fun nativeKey(keyCode: Int, down: Boolean): Boolean
    private external fun nativeText(ch: Char)
    private external fun nativeClipboard(text: ByteArray)

    companion object {
        val available: Boolean by lazy {
            android.os.Build.VERSION.SDK_INT >= 31 && runCatching { System.loadLibrary("vexadesktop") }.isSuccess
        }
    }
}
