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
import com.termux.x11.LorieView
import java.io.File

/** Real X11 view hosted by GameActivity. The runtime messenger stays with the activity. */
class ProtonSession(
    private val context: Context,
    private val onRendererReady: () -> Unit,
    private val onFailed: (String) -> Unit,
) : GameSession {
    override val view: LorieView =
        LorieView(context).apply {
            setScreenSize(ProtonLaunch.SCREEN_WIDTH, ProtonLaunch.SCREEN_HEIGHT)
            setConnectionListener { requestRenderer() }
            isFocusable = true
            isFocusableInTouchMode = true
        }

    override var rendererReady: Boolean = false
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

    override fun start(rootfs: File) {
        check(!released && !xBound) { "X11 session already started or released" }
        this.rootfs = rootfs
        val intent = Intent(context, RealX11Service::class.java)
        // Input and windows go through the X server; keep it in the client's (top-app) group.
        xBound = context.bindService(intent, connection, Context.BIND_AUTO_CREATE or Context.BIND_IMPORTANT)
        if (!xBound) onFailed("Cannot bind X11 service")
    }

    override fun key(
        keyCode: Int,
        down: Boolean,
    ) {
        // Scan code 0 lets Lorie use its Android key table.
        view.sendKeyEvent(0, keyCode, down)
    }

    override fun move(
        dx: Float,
        dy: Float,
    ) = view.sendMouseEvent(dx, dy, 0, false, true)

    override fun button(
        button: Int,
        down: Boolean,
    ) = view.sendMouseEvent(0f, 0f, button, down, true)

    override fun typeText(text: String) = view.sendTextEvent(text.toByteArray(Charsets.UTF_8))

    override fun release() {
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
            view.setPointerListener(display::pointerMoved)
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
}
