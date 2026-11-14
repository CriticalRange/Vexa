package com.critical.vexaemulator.runtime

import android.app.Service
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.pm.ServiceInfo
import com.critical.vexaemulator.R
import android.content.ComponentName
import android.content.Intent
import android.content.ServiceConnection
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.Looper
import android.os.Message
import android.os.Messenger
import android.os.Process
import android.view.Surface
import com.critical.vexaemulator.logging.LogCategory
import com.critical.vexaemulator.logging.LogLevel
import com.critical.vexaemulator.logging.VexaLogger

private const val MAX_PENDING_LOGS = 128

class RuntimeService : Service() {
    private var headlessForeground = false

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == "com.critical.vexaemulator.HEADLESS_STOP") {
            sendStopToWorker()
            endHeadlessForeground()
            return START_NOT_STICKY
        }
        if (intent?.action == "com.critical.vexaemulator.HEADLESS_START") {
            val manager = getSystemService(NotificationManager::class.java)
            manager.createNotificationChannel(NotificationChannel("headless", "VEXA arka plan oturumu", NotificationManager.IMPORTANCE_LOW))
            val stop = PendingIntent.getService(this, 1, Intent(this, RuntimeService::class.java).apply {
                action = "com.critical.vexaemulator.HEADLESS_STOP"
            }, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
            val notification = Notification.Builder(this, "headless")
                .setSmallIcon(R.mipmap.ic_launcher)
                .setContentTitle("VEXA arka planda çalışıyor")
                .setContentText("Oyun oturumu ekran açılmadan sürüyor.")
                .setOngoing(true)
                .addAction(Notification.Action.Builder(null, "Durdur", stop).build())
                .build()
            if (Build.VERSION.SDK_INT >= 34) {
                startForeground(41, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
            } else {
                startForeground(41, notification)
            }
            headlessForeground = true
        }
        return START_NOT_STICKY
    }

    private fun endHeadlessForeground() {
        if (!headlessForeground) return
        headlessForeground = false
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
    }

    private var clientMessenger: Messenger? = null
    private var workerMessenger: Messenger? = null
    private var workerBound = false
    private var workerBinding = false
    private var workerRegistered = false
    private val launchState = WorkerLaunchState()
    private val connectionHandler = Handler(Looper.getMainLooper())
    private var workerEpoch = 0L
    private var workerConnection: ServiceConnection? = null
    private var pendingSurface: Surface? = null
    private var headlessRenderSurface: HeadlessRenderSurface? = null
    private var presentThread: HandlerThread? = null

    private fun closeHeadlessRenderSurface() {
        headlessRenderSurface?.close()
        headlessRenderSurface = null
        presentThread?.quitSafely()
        presentThread = null
    }

    private fun getSurfaceCompat(bundle: Bundle): Surface? {
        bundle.classLoader = Surface::class.java.classLoader
        return if (Build.VERSION.SDK_INT >= 33) {
            bundle.getParcelable(RuntimeIpc.KEY_SURFACE, Surface::class.java)
        } else {
            @Suppress("DEPRECATION")
            bundle.getParcelable(RuntimeIpc.KEY_SURFACE)
        }
    }

    private fun sendSurfaceToWorker(surface: Surface?) {
        val target = workerMessenger ?: return
        val out = Message.obtain(
            null,
            RuntimeIpc.MSG_WORKER_SET_SURFACE
        ).apply {
            replyTo = workerReplyMessenger
            data = Bundle().apply {
                putParcelable(RuntimeIpc.KEY_SURFACE, surface)
            }
        }
        runCatching { target.send(out) }
    }

    private val workerReplyHandler = object : Handler(Looper.getMainLooper()) {
        override fun handleMessage(msg: Message) {
            when (msg.what) {
                RuntimeIpc.MSG_WORKER_START_RESULT -> {
                    if (!launchState.inFlight) return
                    launchState.completed()
                    val code = msg.data.getInt(RuntimeIpc.KEY_CODE, -999)
                    sendStartResult(code)
                    // FEX state is single-use; release the worker so the next launch gets a fresh process.
                    unbindWorkerSafe()
                    endHeadlessForeground()
                }

                RuntimeIpc.MSG_LOG_EVENT -> {
                    val d = msg.data
                    emitLog(
                        level = d.getString(RuntimeIpc.KEY_LEVEL).orEmpty().ifBlank { "INFO" },
                        category = d.getString(RuntimeIpc.KEY_CATEGORY).orEmpty()
                            .ifBlank { "RUNTIME" },
                        message = d.getString(RuntimeIpc.KEY_MESSAGE).orEmpty(),
                        fieldsJson = d.getString(RuntimeIpc.KEY_FIELDS_JSON).orEmpty()
                            .ifBlank { "{}" }
                    )
                }

                else -> super.handleMessage(msg)
            }
        }
    }

    private var workerReplyMessenger = Messenger(workerReplyHandler)
    private fun connectionFor(epoch: Long) = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            if (epoch != workerEpoch) return
            connectionHandler.removeCallbacksAndMessages(null)
            workerMessenger = Messenger(service)
            workerBinding = true
            workerBound = true
            updateWorkerConnectionState(RuntimeIpc.WORKER_CONNECTED)
            emitLog("INFO", "BOOT", "Runtime worker connected")
            pendingSurface?.let {
                sendSurfaceToWorker(it)
            }
            launchState.takePending()?.let {
                sendStartToWorker(it)
            }
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            if (epoch != workerEpoch) return
            workerLost("Runtime worker disconnected")
        }

        override fun onBindingDied(name: ComponentName?) {
            if (epoch != workerEpoch) return
            workerLost("Runtime worker binding died")
        }

        override fun onNullBinding(name: ComponentName?) {
            if (epoch != workerEpoch) return
            workerLost("Runtime worker returned a null binding")
        }
    }

    private fun workerLost(reason: String) {
        val hadLaunch = launchState.disconnected()
        unbindWorkerSafe()
        updateWorkerConnectionState(RuntimeIpc.WORKER_DISCONNECTED)
        emitLog("ERROR", "BOOT", reason)
        // Never replay a request that may already have executed guest code.
        // Release the dead registration; the next launch binds a fresh worker.
        if (hadLaunch) sendStartResult(-302)
        endHeadlessForeground()
    }

    private fun bindWorker() {
        if (workerBound || workerBinding) return
        updateWorkerConnectionState(RuntimeIpc.WORKER_CONNECTING)
        val epoch = ++workerEpoch
        val connection = connectionFor(epoch)
        workerConnection = connection
        workerReplyMessenger = Messenger(object : Handler(Looper.getMainLooper()) {
            override fun handleMessage(msg: Message) {
                if (epoch == workerEpoch) workerReplyHandler.handleMessage(msg)
            }
        })
        val intent = Intent(this, RuntimeWorkerService::class.java)
        // BIND_IMPORTANT gives the worker this process's scheduling group, which is
        // top-app only because GameActivity/HeadlessLaunchActivity also bind
        // :runtime with BIND_IMPORTANT. Without both hops the worker sits in the
        // /foreground cpuset without the big core.
        val ok = runCatching {
            bindService(intent, connection, BIND_AUTO_CREATE or BIND_IMPORTANT)
        }.getOrDefault(false)
        workerBinding = ok
        workerRegistered = ok
        if (ok) connectionHandler.postDelayed({
            if (epoch == workerEpoch) workerLost("Runtime worker connection timed out")
        }, 10_000)
        if (!ok) {
            workerLost("Cannot bind RuntimeWorkerService")
        }
    }

    private fun unbindWorkerSafe() {
        ++workerEpoch // Invalidate queued Binder replies before a replacement can bind.
        connectionHandler.removeCallbacksAndMessages(null)
        val connection = workerConnection
        if (workerRegistered && connection != null) runCatching { unbindService(connection) }
        workerConnection = null
        workerRegistered = false
        workerBinding = false
        workerBound = false
        workerMessenger = null
    }

    private fun sendStartToWorker(request: LaunchRequest) {
        if (launchState.inFlight) {
            emitLog("WARN", "BOOT", "Ignoring duplicate launch while a guest is running")
            return
        }
        val target = workerMessenger
        if (target == null) {
            if (!launchState.queue(request)) {
                emitLog("WARN", "BOOT", "Ignoring duplicate queued launch")
                return
            }
            bindWorker()
            emitLog("WARN", "BOOT", "Worker not bound yet, launch queued")
            return
        }

        val out = Message.obtain(
            null,
            RuntimeIpc.MSG_WORKER_START_RUNTIME
        ).apply {
            replyTo = workerReplyMessenger
            data = Bundle().apply {
                putString(
                    RuntimeIpc.KEY_EXECUTABLE,
                    request.executablePath
                )
                putString(
                    RuntimeIpc.KEY_ROOTFS_PATH,
                    request.rootfsPath
                )
                putString(
                    RuntimeIpc.KEY_THUNK_HOST_PATH,
                    request.thunkHostPath
                )
                putString(
                    RuntimeIpc.KEY_THUNK_GUEST_PATH,
                    request.thunkGuestPath
                )
                putString(
                    RuntimeIpc.KEY_WORKING_DIRECTORY,
                    request.workingDirectory
                )
                putString(
                    RuntimeIpc.KEY_ARTIFACT_DIRECTORY,
                    request.artifactDirectory
                )
                putStringArrayList(
                    RuntimeIpc.KEY_LAUNCH_ENV,
                    ArrayList(request.launchEnv)
                )
                putStringArrayList(
                    RuntimeIpc.KEY_LAUNCH_ARGS,
                    ArrayList(request.launchArgs)
                )
            }
        }

        launchState.submitted()
        runCatching { target.send(out) }.onFailure {
            workerLost("Failed to send start request to worker")
        }
    }

    private fun sendStopToWorker() {
        launchState.cancelPending()
        val target = workerMessenger ?: return
        val out = Message.obtain(
            null,
            RuntimeIpc.MSG_WORKER_STOP_RUNTIME
        ).apply {
            replyTo = workerReplyMessenger
        }
        runCatching { target.send(out) }
    }

    private val pendingLogs = ArrayDeque<PendingLog>()
    private var workerConnectionState = RuntimeIpc.WORKER_CONNECTING

    private fun updateWorkerConnectionState(state: Int) {
        workerConnectionState = state
        sendWorkerConnectionState()
    }

    private fun sendWorkerConnectionState() {
        val target = clientMessenger ?: return
        val message = Message.obtain(null, RuntimeIpc.MSG_WORKER_CONNECTION_STATE).apply {
            data = Bundle().apply { putInt(RuntimeIpc.KEY_WORKER_CONNECTION_STATE, workerConnectionState) }
        }
        runCatching { target.send(message) }
    }

    private val incomingHandler = object : Handler(Looper.getMainLooper()) {
        override fun handleMessage(msg: Message) {
            when (msg.what) {
                RuntimeIpc.MSG_REGISTER_CLIENT -> {
                    clientMessenger = msg.replyTo
                    sendWorkerConnectionState()
                    while (pendingLogs.isNotEmpty()) {
                        val l = pendingLogs.removeFirst()
                        emitLog(l.level, l.category, l.message, l.fieldsJson)
                    }
                    emitLog(
                        level = "INFO",
                        category = "BOOT",
                        message = "Runtime client registered",
                        fieldsJson = """{"runtimePid":"${Process.myPid()}","runtimeProcess":"${android.app.Application.getProcessName()}"}"""
                    )
                }

                RuntimeIpc.MSG_UNREGISTER_CLIENT -> {
                    clientMessenger = null
                }

                RuntimeIpc.MSG_START_RUNTIME -> {
                    val d = msg.data
                    val request = LaunchRequest(
                        executablePath = d.getString(RuntimeIpc.KEY_EXECUTABLE).orEmpty(),
                        rootfsPath = d.getString(RuntimeIpc.KEY_ROOTFS_PATH).orEmpty(),
                        thunkHostPath = d.getString(RuntimeIpc.KEY_THUNK_HOST_PATH).orEmpty(),
                        thunkGuestPath = d.getString(RuntimeIpc.KEY_THUNK_GUEST_PATH).orEmpty(),
                        workingDirectory = d.getString(RuntimeIpc.KEY_WORKING_DIRECTORY).orEmpty(),
                        artifactDirectory = d.getString(RuntimeIpc.KEY_ARTIFACT_DIRECTORY)
                            .orEmpty(),
                        launchEnv =
                            d.getStringArrayList(RuntimeIpc.KEY_LAUNCH_ENV)?.toList().orEmpty(),
                        launchArgs =
                            d.getStringArrayList(RuntimeIpc.KEY_LAUNCH_ARGS)?.toList().orEmpty(),
                    )
                    sendStartToWorker(request)
                }

                RuntimeIpc.MSG_HEADLESS_RENDER_SURFACE -> {
                    val width = msg.data.getInt(RuntimeIpc.KEY_SURFACE_WIDTH, 1280).coerceIn(1, 8192)
                    val height = msg.data.getInt(RuntimeIpc.KEY_SURFACE_HEIGHT, 720).coerceIn(1, 8192)
                    pendingSurface?.release()
                    pendingSurface = null
                    closeHeadlessRenderSurface()
                    try {
                        val thread = HandlerThread("headless-present").apply { start() }
                        presentThread = thread
                        val target = HeadlessRenderSurface(this@RuntimeService, width, height, Handler(thread.looper))
                        headlessRenderSurface = target
                        pendingSurface = target.surface
                        sendSurfaceToWorker(pendingSurface)
                        emitLog("INFO", "SURFACE", "Offscreen runtime surface created", """{"width":$width,"height":$height}""")
                    } catch (e: Exception) {
                        closeHeadlessRenderSurface()
                        emitLog("ERROR", "SURFACE", "Offscreen surface creation failed: ${e.message}")
                    }
                }

                RuntimeIpc.MSG_SURFACE_CREATED -> {
                    closeHeadlessRenderSurface()
                    val surface = getSurfaceCompat(msg.data)
                    pendingSurface?.release()
                    pendingSurface = surface
                    emitLog("INFO", "SURFACE", "Surface created in UI process")
                    sendSurfaceToWorker(surface)
                }

                RuntimeIpc.MSG_SURFACE_CHANGED -> {
                    val d = msg.data
                    val surfaceFormat = d.getInt(RuntimeIpc.KEY_SURFACE_FORMAT, -1)
                    val surfaceWidth = d.getInt(RuntimeIpc.KEY_SURFACE_WIDTH, -1)
                    val surfaceHeight = d.getInt(RuntimeIpc.KEY_SURFACE_HEIGHT, -1)
                    emitLog(
                        "INFO", "SURFACE", "Surface change detected",

                        """{"format":"$surfaceFormat","width":"$surfaceWidth","height":"$surfaceHeight"}"""
                    )
                    val replacement = getSurfaceCompat(d)
                    if (replacement != null) {
                        pendingSurface?.release()
                        pendingSurface = replacement
                    }
                    val current = pendingSurface
                    if (current != null && current.isValid) {
                        sendSurfaceToWorker(current)
                    } else {
                        emitLog(
                            "WARN",
                            "SURFACE",
                            "Surface change arrived but no valid pending surface"
                        )
                        // Detach an invalid producer while waiting for a new UI surface.
                        sendSurfaceToWorker(null)
                    }
                }

                RuntimeIpc.MSG_SURFACE_DESTROYED -> {
                    emitLog("INFO", "SURFACE", "Surface destroyed in UI process")
                    sendSurfaceToWorker(null)
                    pendingSurface?.release()
                    pendingSurface = null
                    closeHeadlessRenderSurface()
                }

                RuntimeIpc.MSG_STOP_RUNTIME -> {
                    sendStopToWorker()
                    emitLog("INFO", "BOOT", "Runtime stop requested")
                    endHeadlessForeground()
                }

                else -> super.handleMessage(msg)
            }
        }
    }

    private val serviceMessenger = Messenger(incomingHandler)

    private data class PendingLog(
        val level: String,
        val category: String,
        val message: String,
        val fieldsJson: String,
    )

    private fun emitLog(
        level: String,
        category: String,
        message: String,
        fieldsJson: String = "{}"
    ) {
        val target = clientMessenger
        if (target == null) {
            if (pendingLogs.size >= MAX_PENDING_LOGS) {
                pendingLogs.removeFirst()
            }
            pendingLogs.addLast(PendingLog(level, category, message, fieldsJson))
            return
        }
        val out = Message.obtain(null, RuntimeIpc.MSG_LOG_EVENT).apply {
            data = Bundle().apply {
                putString(RuntimeIpc.KEY_LEVEL, level)
                putString(RuntimeIpc.KEY_CATEGORY, category)
                putString(RuntimeIpc.KEY_MESSAGE, message)
                putString(RuntimeIpc.KEY_FIELDS_JSON, fieldsJson)
            }
        }
        runCatching {
            target?.send(out)
        }
    }

    override fun onCreate() {
        super.onCreate()
        // This runs in :runtime process
        // Don't need FEXCore loadLibrary here, native-side handles it
        bindWorker()
        emitLog(
            "INFO",
            "BOOT",
            "RuntimeService created in :runtime",
            """{"runtimePid":"${Process.myPid()}","runtimeProcess":"${android.app.Application.getProcessName()}"}"""
        )
        VexaLogger.log(
            LogLevel.INFO,
            LogCategory.BOOT,
            "RuntimeService created in :runtime",
            fields = mapOf(
                "runtimePid" to Process.myPid().toString(),
                "runtimeProcess" to android.app.Application.getProcessName()
            )
        )
    }

    override fun onBind(intent: Intent): IBinder = serviceMessenger.binder

    private fun sendStartResult(code: Int) {
        val target = clientMessenger ?: return
        val out = Message.obtain(null, RuntimeIpc.MSG_START_RESULT).apply {
            data = Bundle().apply {
                putInt(RuntimeIpc.KEY_CODE, code)
            }
        }
        runCatching { target.send(out) }
    }

    override fun onDestroy() {
        sendStopToWorker()
        unbindWorkerSafe()
        pendingSurface?.release()
        pendingSurface = null
        closeHeadlessRenderSurface()
        super.onDestroy()
    }
}
