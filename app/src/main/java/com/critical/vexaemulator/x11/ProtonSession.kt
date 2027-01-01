package com.critical.vexaemulator.x11

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.Message
import android.os.Messenger
import android.os.ParcelFileDescriptor
import android.view.KeyEvent
import com.critical.vexaemulator.input.XKeys
import com.critical.vexaemulator.input.guestKeyPlan
import com.termux.x11.LorieView
import java.io.File

/** Real X11 view hosted by GameActivity. The runtime messenger stays with the activity. */
class ProtonSession(
    private val context: Context,
    private val onRendererReady: () -> Unit,
    private val onFailed: (String) -> Unit,
) {
    val view: LorieView =
        LorieView(context).apply {
            setScreenSize(ProtonLaunch.SCREEN_WIDTH, ProtonLaunch.SCREEN_HEIGHT)
            setConnectionListener { requestRenderer() }
            isFocusable = true
            isFocusableInTouchMode = true
        }

    var rendererReady: Boolean = false
        private set

    private var rootfs: File? = null
    private var xserver: Messenger? = null
    private var xBound = false
    private var xReady = false
    private var released = false
    private var direct: DirectDisplay? = null

    private val replies =
        Messenger(
            object : Handler(Looper.getMainLooper()) {
                override fun handleMessage(msg: Message) {
                    if (released) {
                        if (msg.what == RealX11Service.RENDERER) rendererDescriptor(msg.data)?.close()
                        return
                    }
                    when (msg.what) {
                        RealX11Service.READY -> {
                            xReady = true
                            requestRenderer()
                        }
                        RealX11Service.RENDERER -> attachRenderer(msg)
                        RealX11Service.FAILED -> onFailed(msg.data.getString(RealX11Service.ERROR).orEmpty())
                        else -> super.handleMessage(msg)
                    }
                }
            },
        )

    private val connection =
        object : ServiceConnection {
            override fun onServiceConnected(
                name: ComponentName,
                binder: IBinder,
            ) {
                if (released) return
                xserver = Messenger(binder)
                val installed = rootfs ?: return
                send(
                    RealX11Service.START,
                    Bundle().apply {
                        putString(RealX11Service.ROOTFS, installed.path)
                        putInt(RealX11Service.WIDTH, ProtonLaunch.SCREEN_WIDTH)
                        putInt(RealX11Service.HEIGHT, ProtonLaunch.SCREEN_HEIGHT)
                    },
                )
            }

            override fun onBindingDied(name: ComponentName) {
                onServiceDisconnected(name)
                if (xBound) runCatching { context.unbindService(this) }
                xBound = false
            }

            override fun onNullBinding(name: ComponentName) {
                onBindingDied(name)
            }

            override fun onServiceDisconnected(name: ComponentName) {
                xserver = null
                xReady = false
                rendererReady = false
                if (!released) onFailed("X11 server process disconnected")
            }
        }

    fun start(rootfs: File) {
        check(!released && !xBound) { "X11 session already started or released" }
        this.rootfs = rootfs
        val intent = Intent(context, RealX11Service::class.java)
        // The X server presents every Proton frame; keep it in the client's (top-app) group.
        xBound = context.bindService(intent, connection, Context.BIND_AUTO_CREATE or Context.BIND_IMPORTANT)
        if (!xBound) onFailed("Cannot bind X11 service")
    }

    fun dispatchKey(event: KeyEvent): Boolean = view.dispatchKeyEvent(event)

    fun escape() {
        view.sendKeyEvent(0, KeyEvent.KEYCODE_BACK, true)
        view.sendKeyEvent(0, KeyEvent.KEYCODE_BACK, false)
    }

    fun typeText(text: String) {
        view.sendTextEvent(text.toByteArray(Charsets.UTF_8))
    }

    fun typeChar(ch: Char) {
        val plan = guestKeyPlan(ch)
        if (plan == null || plan.keysym >= 0x01000000) {
            typeText(ch.toString())
            return
        }
        if (plan.shift) setKeysym(XKeys.SHIFT_L, true)
        setKeysym(plan.keysym, true)
        setKeysym(plan.keysym, false)
        if (plan.shift) setKeysym(XKeys.SHIFT_L, false)
    }

    fun tapKeysym(keysym: Int) {
        setKeysym(keysym, true)
        setKeysym(keysym, false)
    }

    /** Scan code stays 0 so Lorie uses its Android key table. */
    fun setKeysym(
        keysym: Int,
        down: Boolean,
    ) {
        val code = androidKeyCode(keysym) ?: return
        view.sendKeyEvent(0, code, down)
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
                if (dx != 0f || dy != 0f) view.sendMouseEvent(dx, dy, 0, false, true)
            }
            4, 5 -> view.sendMouseEvent(0f, 0f, (state ushr 24) and 0xff, type == 4, true)
            else -> Unit
        }
    }

    fun release() {
        if (released) return
        released = true
        rendererReady = false
        xReady = false
        view.release()
        direct?.close()
        direct = null
        send(RealX11Service.STOP)
        if (xBound) {
            runCatching { context.unbindService(connection) }
            xBound = false
        }
    }

    private fun requestRenderer() {
        if (!released && xReady && view.isAttachedToWindow) send(RealX11Service.CONNECT_RENDERER)
    }

    private fun attachRenderer(msg: Message) {
        msg.data.classLoader = ParcelFileDescriptor::class.java.classLoader
        val descriptor = rendererDescriptor(msg.data)
        if (descriptor == null) {
            onFailed("X11 renderer descriptor missing")
            return
        }
        view.connect(descriptor)
        // The X server is up, so the directory of its socket exists.
        if (direct == null) rootfs?.let { installed ->
            val display = DirectDisplay(installed)
            direct = display
            view.setSurfaceListener(display::show)
        }
        rendererReady = true
        view.requestFocus()
        onRendererReady()
    }

    private fun rendererDescriptor(data: Bundle): ParcelFileDescriptor? =
        if (Build.VERSION.SDK_INT >= 33) {
            data.getParcelable(RealX11Service.FD, ParcelFileDescriptor::class.java)
        } else {
            @Suppress("DEPRECATION")
            data.getParcelable(RealX11Service.FD)
        }

    private fun send(
        what: Int,
        data: Bundle = Bundle(),
    ): Boolean {
        val target = xserver ?: return false
        return runCatching {
            target.send(
                Message.obtain(null, what).apply {
                    this.data = data
                    replyTo = replies
                },
            )
            true
        }.getOrElse {
            onFailed("Service connection failed: ${it.message}")
            false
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
}
