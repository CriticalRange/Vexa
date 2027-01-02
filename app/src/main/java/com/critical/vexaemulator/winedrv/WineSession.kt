package com.critical.vexaemulator.winedrv

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Handler
import android.os.Looper
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import com.critical.vexaemulator.x11.GameSession
import com.critical.vexaemulator.x11.HeadlessX11Client
import com.critical.vexaemulator.x11.ProtonLaunch
import com.critical.vexaemulator.x11.ProtonVexa
import java.io.File

/** A Windows game without an X server. Steam's client needs one; with [steam] it gets its own, which nobody sees. */
class WineSession(
    private val context: Context,
    stretch: Boolean,
    private val steam: Boolean,
    private val onRendererReady: () -> Unit,
    private val onFailed: (String) -> Unit,
) : GameSession {
    private val clipboard = context.getSystemService(ClipboardManager::class.java)
    private val desktop = WineDisplay { text -> view.post { takeWindowsText(text) } }
    private val rate = ProtonVexa.refreshRate(context)
    private var clipTime = 0L
    private var released = false
    private val steamDisplay = HeadlessX11Client(context)

    override val view = DisplayView(context)
    override var rendererReady = false
        private set

    /** Fill the screen instead of keeping the picture's shape; may change while the game runs. */
    var stretch: Boolean = stretch
        set(value) {
            field = value
            view.show()
        }

    override fun start(rootfs: File) {
        check(!released && !rendererReady) { "Display already started or released" }
        if (!desktop.listen(socket(context).path, ProtonLaunch.SCREEN_WIDTH, ProtonLaunch.SCREEN_HEIGHT, Math.round(rate))) {
            onFailed("winevexa.drv: this phone cannot show its windows")
            return
        }
        view.show()
        if (!steam) return ready()
        kotlin.concurrent.thread(name = "steam-display") {
            val failure = runCatching {
                steamDisplay.start(rootfs.path, ProtonLaunch.SCREEN_WIDTH, ProtonLaunch.SCREEN_HEIGHT, draw = false)
            }.exceptionOrNull()
            Handler(Looper.getMainLooper()).post {
                when {
                    released -> steamDisplay.close()
                    failure != null -> onFailed("The Steam client's display: ${failure.message}")
                    else -> ready()
                }
            }
        }
    }

    private fun ready() {
        rendererReady = true
        view.requestFocus()
        onRendererReady()
    }

    override fun release() {
        if (released) return
        released = true
        rendererReady = false
        desktop.close()
        if (steam) steamDisplay.close()
    }

    override fun key(keyCode: Int, down: Boolean) = view.key(keyCode, down)

    override fun move(dx: Float, dy: Float) = desktop.move(dx, dy)

    override fun button(button: Int, down: Boolean) = view.button(button, down)

    override fun typeText(text: String) {
        for (ch in text) if (ch == '\n') tapKeysym(0xff0d) else desktop.text(ch)
    }

    private fun takeWindowsText(text: String) {
        if (released) return
        clipboard.setPrimaryClip(ClipData.newPlainText("Windows", text))
        clipTime = clipboard.primaryClipDescription?.timestamp ?: 0
    }

    /** Only when there is something new: Android tells the player each time an app reads the clipboard. */
    private fun givePhoneText() {
        val time = clipboard.primaryClipDescription?.takeIf { it.hasMimeType("text/*") }?.timestamp ?: return
        if (time == clipTime) return
        clipTime = time
        clipboard.primaryClip?.takeIf { it.itemCount > 0 }?.getItemAt(0)?.text?.let { desktop.clipboard(it.toString()) }
    }

    /** Draws nothing itself; the windows are layers over its surface. */
    inner class DisplayView(context: Context) : SurfaceView(context), SurfaceHolder.Callback {
        private val keys = mutableSetOf<Int>()
        private val buttons = mutableSetOf<Int>()
        private var touchButton = 0
        private var hasSurface = false

        init {
            isFocusable = true
            isFocusableInTouchMode = true
            holder.addCallback(this)
        }

        fun show() {
            if (hasSurface) desktop.show(holder.surface, width, height, rate, stretch)
        }

        override fun surfaceCreated(holder: SurfaceHolder) = Unit

        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
            hasSurface = true
            desktop.show(holder.surface, width, height, rate, stretch)
        }

        override fun surfaceDestroyed(holder: SurfaceHolder) {
            hasSurface = false
            desktop.show(null, 0, 0, rate, stretch)
        }

        fun key(keyCode: Int, down: Boolean) {
            if (desktop.key(keyCode, down)) if (down) keys += keyCode else keys -= keyCode
        }

        fun button(button: Int, down: Boolean) {
            if (button !in 1..5) return
            if (down) buttons += button else buttons -= button
            desktop.button(button, down)
        }

        override fun onWindowFocusChanged(focused: Boolean) {
            super.onWindowFocusChanged(focused)
            if (focused) givePhoneText()
            else {
                // Their release would go to whatever has the focus now.
                keys.toList().forEach { key(it, false) }
                buttons.toList().forEach { button(it, false) }
            }
        }

        // A finger is the left mouse button at its place.
        override fun onTouchEvent(event: MotionEvent): Boolean {
            val down = event.actionMasked == MotionEvent.ACTION_DOWN
            if (down) requestFocus()
            desktop.place(event.x, event.y, down && !event.isFromSource(InputDevice.SOURCE_MOUSE))
            if (down) {
                touchButton = when {
                    event.buttonState and MotionEvent.BUTTON_SECONDARY != 0 -> 3
                    event.buttonState and MotionEvent.BUTTON_TERTIARY != 0 -> 2
                    else -> 1
                }
                button(touchButton, true)
            } else if (event.actionMasked == MotionEvent.ACTION_UP || event.actionMasked == MotionEvent.ACTION_CANCEL) {
                if (touchButton in buttons) button(touchButton, false)
            }
            return true
        }

        override fun onGenericMotionEvent(event: MotionEvent): Boolean {
            if (!event.isFromSource(InputDevice.SOURCE_CLASS_POINTER)) return super.onGenericMotionEvent(event)
            desktop.place(event.x, event.y, event.actionMasked == MotionEvent.ACTION_HOVER_ENTER)
            when (event.actionMasked) {
                MotionEvent.ACTION_BUTTON_PRESS, MotionEvent.ACTION_BUTTON_RELEASE -> {
                    val button = when (event.actionButton) {
                        MotionEvent.BUTTON_PRIMARY -> 1
                        MotionEvent.BUTTON_TERTIARY -> 2
                        MotionEvent.BUTTON_SECONDARY -> 3
                        MotionEvent.BUTTON_BACK -> 4
                        MotionEvent.BUTTON_FORWARD -> 5
                        else -> 0
                    }
                    val pressed = event.actionMasked == MotionEvent.ACTION_BUTTON_PRESS
                    // onTouchEvent reports the first button too.
                    if (pressed != button in buttons) button(button, pressed)
                }
                MotionEvent.ACTION_SCROLL -> {
                    desktop.wheel(Math.round(event.getAxisValue(MotionEvent.AXIS_VSCROLL) * 120), false)
                    desktop.wheel(Math.round(event.getAxisValue(MotionEvent.AXIS_HSCROLL) * 120), true)
                }
            }
            return true
        }

        override fun onCheckIsTextEditor() = true

        override fun onCreateInputConnection(info: EditorInfo): InputConnection {
            info.inputType = android.text.InputType.TYPE_CLASS_TEXT
            info.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI
            return object : BaseInputConnection(this, false) {
                override fun commitText(text: CharSequence, position: Int): Boolean {
                    typeText(text.toString())
                    return true
                }

                override fun deleteSurroundingText(before: Int, after: Int): Boolean {
                    repeat(before.coerceIn(0, 1024)) { tapKeysym(0xff08) }
                    repeat(after.coerceIn(0, 1024)) { tapKeysym(0xffff) }
                    return true
                }
            }
        }
    }

    companion object {
        /** What the driver in Wine connects to (VEXA_DRIVER_SOCKET). */
        fun socket(context: Context) = File(ProtonVexa.root(context), "tmp/vexa-desktop")

        /** The launch asks for it with VEXA_GRAPHICS_DRIVER=vexa, and this phone and its Wine can do it. */
        fun isWanted(context: Context, environment: List<String>): Boolean =
            environment.lastOrNull { it.startsWith("VEXA_GRAPHICS_DRIVER=") }?.substringAfter('=') == "vexa" &&
                WineDisplay.available && File(ProtonVexa.root(context), "lib/wine/aarch64-unix/winevexa.so").isFile
    }
}
