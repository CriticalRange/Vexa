package com.critical.vexaemulator.x11

import android.view.Surface
import java.io.File

/** Shows the games' own buffers, and the pointer, over the X server's view (cpp/x11/direct_display.cpp). */
class DirectDisplay(rootfs: File) {
    private var listener = -1

    init {
        // Games look for it next to the X server's socket, see DirectPresenter::SocketPath.
        val path = File(rootfs, "tmp/.X11-unix/X0.vexa").path
        if (available) listener = runCatching { nativeListen(path) }.getOrDefault(-1)
    }

    fun show(
        surface: Surface?,
        left: Int,
        top: Int,
        right: Int,
        bottom: Int,
        refreshRate: Float,
    ) {
        if (listener >= 0) nativeSetView(surface, left, top, right, bottom, refreshRate)
    }

    /** Input went to the X server, so the pointer shown over the game may move. */
    fun pointerMoved() {
        if (listener >= 0) nativePointerMoved()
    }

    fun close() {
        if (listener < 0) return
        nativeSetView(null, 0, 0, 0, 0, 0f)
        nativeStop(listener)
        listener = -1
    }

    private external fun nativeListen(path: String): Int

    private external fun nativePointerMoved()

    private external fun nativeStop(listener: Int)

    private external fun nativeSetView(
        surface: Surface?,
        left: Int,
        top: Int,
        right: Int,
        bottom: Int,
        refreshRate: Float,
    )

    private companion object {
        val available = runCatching { System.loadLibrary("vexadisplay") }.isSuccess
    }
}
