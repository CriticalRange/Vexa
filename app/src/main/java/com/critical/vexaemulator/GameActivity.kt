package com.critical.vexaemulator

import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.ComponentName
import android.content.Context
import com.critical.vexaemulator.state.*
import android.content.Intent
import android.content.ServiceConnection
import android.content.pm.ActivityInfo
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.Message
import android.os.Messenger
import android.os.Process
import android.os.SystemClock
import android.util.Log
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import java.nio.ByteBuffer
import java.nio.ByteOrder
import androidx.activity.ComponentActivity
import androidx.activity.OnBackPressedCallback
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.TransformOrigin
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import com.critical.vexaemulator.input.FloatingKeyboard
import com.critical.vexaemulator.input.GuestKeyboard
import com.critical.vexaemulator.input.guestKeyPlan
import com.critical.vexaemulator.input.GuestPadOverlay
import com.critical.vexaemulator.input.GuestPadState
import com.critical.vexaemulator.input.PadProfiles
import com.critical.vexaemulator.input.PadCtl
import com.critical.vexaemulator.input.PadSink
import com.critical.vexaemulator.input.XKeys
import java.io.File as JFile
import com.critical.vexaemulator.logging.LogCategory
import com.critical.vexaemulator.logging.LogLevel
import com.critical.vexaemulator.logging.LogStore
import com.critical.vexaemulator.logging.VexaLogger
import com.critical.vexaemulator.runtime.LaunchRequest
import com.critical.vexaemulator.runtime.RuntimeIpc
import com.critical.vexaemulator.runtime.RuntimeService
import com.critical.vexaemulator.steam.SteamLink
import com.critical.vexaemulator.guest.GuestProgram
import com.critical.vexaemulator.ui.EDGE_HANDLE_HEIGHT
import com.critical.vexaemulator.ui.EDGE_HANDLE_WIDTH
import com.critical.vexaemulator.ui.EdgeHandle
import com.critical.vexaemulator.ui.GameDebugPanel
import com.critical.vexaemulator.ui.CloudConflictDialog
import com.critical.vexaemulator.ui.GameLoadingOverlay
import com.critical.vexaemulator.ui.QuickPanel
import com.critical.vexaemulator.ui.VexaPrefs
import com.critical.vexaemulator.ui.rememberHaptics
import com.critical.vexaemulator.ui.theme.VexaEmulatorTheme
import com.critical.vexaemulator.ui.theme.VexaMotion
import com.critical.vexaemulator.ui.theme.VexaTheme
import com.critical.vexaemulator.ui.theme.VoidColors
import com.critical.vexaemulator.ui.theme.resolveDark
import com.critical.vexaemulator.x11.ProtonLaunch
import com.critical.vexaemulator.winedrv.WineSession
import com.critical.vexaemulator.x11.GameSession
import com.critical.vexaemulator.x11.ProtonSession
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.util.concurrent.atomic.AtomicBoolean

private const val WORKER_PROCESS = "com.critical.vexaemulator:runtime_worker"
private const val LOGCAT_TAG_RUNTIME_EXIT = "Vexa-RuntimeExit"

class GameActivity : ComponentActivity(), SurfaceHolder.Callback {
    companion object {
        const val EXTRA_PROGRAM_ID = "programId"
        /** Optional UI override, forwarded as VEXA_GRAPHICS_BACKEND for Megabonk. */
        const val EXTRA_GRAPHICS_BACKEND = "graphicsBackend"
        const val EXTRA_DIRECT_LAUNCH = "directLaunch"
        const val EXTRA_DIRECT_EXECUTABLE = "directExecutable"
        const val EXTRA_DIRECT_ROOTFS = "directRootfs"
        const val EXTRA_DIRECT_THUNK_HOST = "directThunkHost"
        const val EXTRA_DIRECT_THUNK_GUEST = "directThunkGuest"
        const val EXTRA_DIRECT_WORKDIR = "directWorkdir"
        const val EXTRA_DIRECT_ARTIFACTS = "directArtifacts"
        const val EXTRA_DIRECT_ENV = "directEnv"
        /** Debug: extra "K=V" strings appended to the program launch env. */
        const val EXTRA_EXTRA_ENV = "extraEnv"
        const val EXTRA_DIRECT_ARGS = "directArgs"
    }
    private lateinit var gameSurfaceView: SurfaceView
    private var isExiting = false

    private var latestSurface: Surface? = null
    private var serviceMessenger: Messenger? = null
    private var runtimeBound = false
    private var pendingLaunchRequest: LaunchRequest? = null
    private var guestLaunchStarted = false
    private var presentedView by mutableStateOf<View?>(null)
    private var windowsGuest by mutableStateOf(false)
    private var proton: GameSession? = null
    private var protonRequest: LaunchRequest? = null
    private fun directLaunchRequest(): LaunchRequest? {
        if (!intent.getBooleanExtra(EXTRA_DIRECT_LAUNCH, false)) return null
        fun required(key: String) = requireNotNull(intent.getStringExtra(key)) { "Missing Steam launch field: $key" }
        return LaunchRequest(
            executablePath = required(EXTRA_DIRECT_EXECUTABLE),
            rootfsPath = required(EXTRA_DIRECT_ROOTFS),
            thunkHostPath = required(EXTRA_DIRECT_THUNK_HOST),
            thunkGuestPath = required(EXTRA_DIRECT_THUNK_GUEST),
            workingDirectory = required(EXTRA_DIRECT_WORKDIR),
            artifactDirectory = required(EXTRA_DIRECT_ARTIFACTS),
            launchEnv = intent.getStringArrayExtra(EXTRA_DIRECT_ENV)?.toList().orEmpty(),
            launchArgs = intent.getStringArrayExtra(EXTRA_DIRECT_ARGS)?.toList().orEmpty(),
        )
    }
    private val pad = GuestPadState()
    private var lastReportedRuntimeExitKey: String? = null
    private var runtimeStarted = false
    private var surfaceWidth = 0
    private var surfaceHeight = 0
    private var guestRootfs: String? = null
    private val gameStats by lazy {
        com.critical.vexaemulator.runtime.GameStats(applicationContext) {
            if (windowsGuest) com.critical.vexaemulator.x11.ProtonVexa.framesFile(applicationContext)
            else (protonRequest?.rootfsPath ?: guestRootfs)?.let { java.io.File(it, "tmp/vexa-frames") }
        }
    }
    private var pointerDown = false
    private var lastPointerX = -1
    private var lastPointerY = -1
    private var lastPointerAtMs = 0L
    private var loggedTouch = false
    private val pointerRecord = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN)

    private val statusId: String?
        get() {
            val id = intent.getStringExtra(EXTRA_PROGRAM_ID)?.takeIf { it.isNotBlank() } ?: return null
            return gameKey(id, com.critical.vexaemulator.guest.GuestCatalog.find(id)?.steamAppId)
        }
    private fun reportGameFailure(explanation: String) {
        statusId?.let { GameStatuses.fail(it, GameIssue(explanation)) }
    }

    private fun closeGameActivity() {
        if (isExiting) return
        isExiting = true
        statusId?.let { GameStatuses.endSession(it) }

        if (proton == null) sendSurfaceDestroyed()
        sendUnregister()
        sendStopRuntime()
        releaseProton()
        uploadCloudSaves()

        if (runtimeBound) {
            runCatching {
                unbindService(runtimeConnection)
            }
            runtimeBound = false
        }

        finish()
        overridePendingTransition(0, 0)
    }

    private var uiIncomingHandler = object : Handler(Looper.getMainLooper()) {
        override fun handleMessage(msg: Message) {
            when (msg.what) {
                RuntimeIpc.MSG_WORKER_CONNECTION_STATE -> {
                    workerConnectionState = msg.data.getInt(
                        RuntimeIpc.KEY_WORKER_CONNECTION_STATE,
                        RuntimeIpc.WORKER_CONNECTING,
                    )
                    if (workerConnectionState == RuntimeIpc.WORKER_DISCONNECTED) showLoading = false
                }
                RuntimeIpc.MSG_START_RESULT -> {
                    // A user-initiated stop may return a nonzero process status;
                    // late results must not replace the already reported outcome.
                    if (isExiting) return
                    // This message means the runtime session is over: either the
                    // guest called exit/exit_group (the code is its exit status)
                    // or the launch failed. The worker process is single-use and
                    // already released by RuntimeService, so close the game.
                    val code =
                        msg.data.getInt(RuntimeIpc.KEY_CODE, -1)
                    VexaLogger.log(
                        level = if (code == 0) LogLevel.INFO else LogLevel.ERROR,
                        category = if (code == 0) LogCategory.ACTIVITY else LogCategory.FAILURE,
                        message = if (code == 0) "Guest exited" else "Runtime session ended ($code)",
                        fields = mapOf(
                            "code" to code.toString()
                        )
                    )
                    statusId?.let { id ->
                        if (code == 0) GameStatuses.clear(id)
                        else GameStatuses.fail(id, GameIssue(
                            "The game stopped before the session completed normally. Try launching again; if it repeats, review the game settings or open logs."))
                    }
                    closeGameActivity()
                }

                RuntimeIpc.MSG_LOG_EVENT -> {
                    if (msg.what == RuntimeIpc.MSG_LOG_EVENT) {
                        val category = msg.data.getString(RuntimeIpc.KEY_CATEGORY).orEmpty()
                        val message = msg.data.getString(RuntimeIpc.KEY_MESSAGE).orEmpty()
                        val fieldsJson = msg.data.getString(RuntimeIpc.KEY_FIELDS_JSON).orEmpty()
                        if (!isExiting && category == "FEX" && message == "ExecuteThread begin") {
                            statusId?.let { GameStatuses.set(it, GamePhase.Running) }
                        }

                        if (category == "BOOT" && message.contains("RuntimeService created")) {
                            runCatching {
                                val obj = org.json.JSONObject(fieldsJson)
                                val pid = obj.optString("runtimePid").toIntOrNull()
                                if (pid != null) lastRuntimePid = pid
                            }
                        }

                        if (category == "BOOT" &&
                            (message.contains("Runtime worker disconnected") ||
                                    message.contains("Runtime worker binding died"))
                        ) {
                            showLoading = false
                            Handler(Looper.getMainLooper()).post {
                                logLatestRuntimeExitInfo("worker_event_t0")
                            }
                            Handler(Looper.getMainLooper()).postDelayed({
                                logLatestRuntimeExitInfo("worker_event_t+500ms")
                            }, 500)
                            Handler(Looper.getMainLooper()).postDelayed({
                                logLatestRuntimeExitInfo("worker_event_t+1500ms")
                            }, 1500)
                        }

                        RuntimeBridge.logFromNative(
                            level = msg.data.getString(RuntimeIpc.KEY_LEVEL).orEmpty(),
                            category = msg.data.getString(RuntimeIpc.KEY_CATEGORY).orEmpty(),
                            message = msg.data.getString(RuntimeIpc.KEY_MESSAGE).orEmpty(),
                            fieldsJson = msg.data.getString(RuntimeIpc.KEY_FIELDS_JSON).orEmpty(),
                        )
                    }
                }

                else -> super.handleMessage(msg)
            }
        }
    }

    private val uiMessenger = Messenger(uiIncomingHandler)

    private var showLoading by mutableStateOf(true)
    private var showDebugMenu by mutableStateOf(false)
    private var hideFilters by mutableStateOf(true)
    private var lastRuntimePid by mutableStateOf<Int?>(null)
    private var workerConnectionState by mutableStateOf(RuntimeIpc.WORKER_CONNECTING)

    // Boot checklist flags, in the order the loading screen lists them.
    private var bootInstalled by mutableStateOf(false)
    private var bootConnected by mutableStateOf(false)
    private var bootLandscape by mutableStateOf(false)
    private var bootPublished by mutableStateOf(false)
    private var bootStarted by mutableStateOf(false)
    private var bootCloudDone by mutableStateOf(false)
    private var cloudDetail by mutableStateOf<String?>(null)
    // The loading screen stays until Valve's client is signed in and the game may start.
    private var steamStarting = false
    private var steamReady by mutableStateOf(false)
    private var steamSkipVisible by mutableStateOf(false)
    private var steamSignInJob: Job? = null
    private val steamSignInSkipped = AtomicBoolean(false)

    private fun skipSteamSignIn() {
        if (!steamSignInSkipped.compareAndSet(false, true)) return
        steamSkipVisible = false
        steamSignInJob?.cancel()
    }
    private var cloudConflict by mutableStateOf<List<com.critical.vexaemulator.steam.CloudConflict>?>(null)
    private var cloudChoice = kotlinx.coroutines.CompletableDeferred<Map<String, com.critical.vexaemulator.steam.CloudChoice>>()

    // Set once the game is about to start: from then on its saves may change.
    private var cloudGame: com.critical.vexaemulator.steam.CloudGame? = null

    private fun uploadCloudSaves() {
        val game = cloudGame ?: return
        cloudGame = null
        com.critical.vexaemulator.steam.CloudUploadService.start(this, game)
    }
    private val bootStep: Int
        get() = listOfNotNull(
            bootInstalled,
            bootCloudDone.takeIf { cloudDetail != null && !windowsGuest },
            bootConnected, bootLandscape, bootPublished,
            steamReady.takeIf { cloudDetail != null && windowsGuest },
            bootStarted,
        ).takeWhile { it }.size
    private var surfaceSizeLabel by mutableStateOf<String?>(null)
    private val sessionStartMs = System.currentTimeMillis()
    private var runtimeConnectedAtMs: Long = 0L
    private var lastReportedExitKey: String? = null


    private fun tryLaunchWithSurface(request: LaunchRequest): Boolean {
        if (runtimeStarted) return true
        val surface = latestSurface
        if (surface == null || !surface.isValid) return false
        // Portrait sizes are the activity before sensorLandscape applies. Publishing
        // one would lock the guest to the wrong resolution.
        if (surfaceWidth <= 1 || surfaceHeight <= 1 || surfaceHeight > surfaceWidth) {
            VexaLogger.log(
                LogLevel.INFO,
                LogCategory.SURFACE,
                "Waiting for a landscape surface",
                mapOf("width" to surfaceWidth.toString(), "height" to surfaceHeight.toString())
            )
            return false
        }
        bootLandscape = true
        surfaceSizeLabel = "$surfaceWidth×$surfaceHeight"
        guestRootfs = request.rootfsPath
        if (!publishGuestWindowSize(request.rootfsPath, surfaceWidth, surfaceHeight)) return false
        publishFitMode(request.rootfsPath)
        publishVsync(request.rootfsPath)
        bootPublished = true
        runtimeStarted = true
        sendSurfaceCreated(surface)
        sendStartRuntime(request)
        bootStarted = true
        // The full-screen overlay sits on top of the guest surface and costs composition time every frame;
        // keep it just long enough for the last checklist tick to land.
        lifecycleScope.launch {
            delay(450)
            showLoading = false
        }
        return true
    }

    private fun publishFitMode(rootfs: String) {
        runCatching {
            val dir = java.io.File(rootfs, "tmp")
            dir.mkdirs()
            java.io.File(dir, "vexa-fit").writeText(if (VexaPrefs.stretchFor(intent.getStringExtra(EXTRA_PROGRAM_ID).orEmpty())) "stretch\n" else "aspect\n")
        }
    }

    // Read by Vexa_GetVsyncOff before each present, so a change works at once.
    private fun publishVsync(rootfs: String) = publishVsync(java.io.File(rootfs, "tmp/vexa-vsync"))

    private fun publishVsync(file: java.io.File) {
        runCatching {
            file.parentFile?.mkdirs()
            val off = VexaPrefs.uncappedFor(intent.getStringExtra(EXTRA_PROGRAM_ID).orEmpty())
            file.writeText(if (off) "off\n" else "game\n")
        }
    }

    private fun publishGuestWindowSize(rootfs: String, width: Int, height: Int): Boolean {
        return try {
            val dir = java.io.File(rootfs, "tmp")
            if (!dir.isDirectory && !dir.mkdirs()) return false
            java.io.File(dir, "vexa-window-size").writeText("$width $height\n")
            java.io.File(dir, "vexa-pointer").writeBytes(ByteArray(0))
            java.io.File(dir, "vexa-mode").delete()
            java.io.File(dir, "vexa-present").writeText("0 0 $width $height 0 0 $width $height $width $height\n")
            VexaLogger.log(
                LogLevel.INFO,
                LogCategory.SURFACE,
                "Published guest window size",
                mapOf("width" to width.toString(), "height" to height.toString())
            )
            true
        } catch (error: Exception) {
            VexaLogger.log(
                LogLevel.ERROR,
                LogCategory.FAILURE,
                "Could not publish guest window size",
                mapOf("error" to (error.message ?: error.javaClass.simpleName))
            )
            false
        }
    }

    // 16-byte little-endian records: type, x, y, state. X11 types are
    // ButtonPress=4, ButtonRelease=5, MotionNotify=6. Button1Mask is 256.
    // Every mouse move and pad tick lands here on the main thread; keep one
    // append stream open instead of mkdirs/length/open/close per record.
    private var pointerOut: java.io.FileOutputStream? = null
    private var pointerBytes = 0L

    /** Set while a game runs in Proton VEXA, whose controller reads this file. */
    private var wineController: java.io.File? = null

    /** The game has a real controller, so the keys and clicks standing in for one stay out. */
    private var controllerOnly = false

    private fun writePointer(type: Int, x: Int, y: Int, state: Int) {
        val records = wineController ?: guestRootfs?.let { java.io.File(it, "tmp/vexa-pointer") } ?: return
        try {
            var out = pointerOut
            if (out == null || pointerBytes > 1_000_000L) {
                val rollover = out != null
                out?.close()
                val file = records
                file.parentFile?.mkdirs()
                // Rollover truncates; the guest reader restarts when the file shrinks.
                out = java.io.FileOutputStream(file, !rollover)
                pointerBytes = if (rollover) 0L else file.length()
                pointerOut = out
            }
            pointerRecord.clear()
            pointerRecord.putInt(type)
            pointerRecord.putInt(x)
            pointerRecord.putInt(y)
            pointerRecord.putInt(state)
            out.write(pointerRecord.array())
            pointerBytes += 16
            if (!loggedTouch) {
                loggedTouch = true
                VexaLogger.log(
                    LogLevel.INFO,
                    LogCategory.SURFACE,
                    "Game touch",
                    mapOf("type" to type.toString(), "x" to x.toString(), "y" to y.toString())
                )
            }
        } catch (_: Exception) {
        }
    }

    private fun handleGameTouch(event: MotionEvent) {
        if (handlePhysicalMouse(event)) return
        if (pad.overlay) return
        val maxX = (surfaceWidth - 1).coerceAtLeast(0)
        val maxY = (surfaceHeight - 1).coerceAtLeast(0)
        val x = event.x.toInt().coerceIn(0, maxX)
        val y = event.y.toInt().coerceIn(0, maxY)
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                pointerDown = true
                writePointer(6, x, y, 0)
                writePointer(4, x, y, 0)
                lastPointerX = x
                lastPointerY = y
                lastPointerAtMs = SystemClock.uptimeMillis()
            }
            MotionEvent.ACTION_MOVE -> {
                if (!pointerDown) return
                val now = SystemClock.uptimeMillis()
                val moved = kotlin.math.abs(x - lastPointerX) >= 4 || kotlin.math.abs(y - lastPointerY) >= 4
                if (!moved && now - lastPointerAtMs < 8L) return
                writePointer(6, x, y, 256)
                lastPointerX = x
                lastPointerY = y
                lastPointerAtMs = now
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                if (!pointerDown) return
                pointerDown = false
                writePointer(6, x, y, 256)
                writePointer(5, x, y, 256)
            }
        }
    }

    private fun sendRegister() {
        val msg = Message.obtain(null, RuntimeIpc.MSG_REGISTER_CLIENT).apply {
            replyTo = uiMessenger
        }
        runCatching {
            serviceMessenger?.send(msg)
        }
    }

    private fun sendUnregister() {
        val msg = Message.obtain(null, RuntimeIpc.MSG_UNREGISTER_CLIENT).apply {
            replyTo = uiMessenger
        }
        runCatching {
            serviceMessenger?.send(msg)
        }
    }

    private fun logLatestRuntimeExitInfo(tag: String) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return

        val am = getSystemService(ActivityManager::class.java) ?: return
        // Query all pids
        val pid = 0
        val exits = runCatching {
            am.getHistoricalProcessExitReasons(
                packageName,
                pid,
                20
            )
        }.getOrElse { e ->
            VexaLogger.log(
                LogLevel.ERROR,
                LogCategory.FAILURE,
                "ExitInfo query failed",
                mapOf(
                    "tag" to tag,
                    "pidFilter" to pid.toString(),
                    "runtimePidHint" to (lastRuntimePid?.toString() ?: ""),
                    "error" to (e.message ?: e.javaClass.simpleName)
                )
            )
            return
        }

        val latestRuntimeProcess = exits
            .asSequence()
            .filter {
                it.processName == WORKER_PROCESS &&
                        it.timestamp >= runtimeConnectedAtMs
            }
            .maxByOrNull { it.timestamp } ?: run {
            VexaLogger.log(
                LogLevel.WARN,
                LogCategory.FAILURE,
                "No runtime exit info yet",
                mapOf(
                    "tag" to tag,
                    "pidFilter" to pid.toString(),
                    "runtimePidHint" to (lastRuntimePid?.toString() ?: ""),
                    "connectedAtMs" to runtimeConnectedAtMs.toString(),
                    "totalExits" to exits.size.toString()
                )
            )
            return
        }

        val exitKey =
            "${latestRuntimeProcess.pid}:${latestRuntimeProcess.timestamp}:${latestRuntimeProcess.reason}:${latestRuntimeProcess.status}"
        if (exitKey == lastReportedRuntimeExitKey) {
            return
        }
        lastReportedRuntimeExitKey = exitKey

        val reasonText = when (latestRuntimeProcess.reason) {
            ApplicationExitInfo.REASON_EXIT_SELF -> "EXIT_SELF"
            ApplicationExitInfo.REASON_SIGNALED -> "SIGNALED"
            ApplicationExitInfo.REASON_LOW_MEMORY -> "LOW_MEMORY"
            ApplicationExitInfo.REASON_CRASH -> "CRASH"
            ApplicationExitInfo.REASON_CRASH_NATIVE -> "CRASH_NATIVE"
            ApplicationExitInfo.REASON_ANR -> "ANR"
            ApplicationExitInfo.REASON_INITIALIZATION_FAILURE -> "INITIALIZATION_FAILURE"
            ApplicationExitInfo.REASON_PERMISSION_CHANGE -> "PERMISSION_CHANGE"
            ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE -> "EXCESSIVE_RESOURCE_USAGE"
            ApplicationExitInfo.REASON_USER_REQUESTED -> "USER_REQUESTED"
            ApplicationExitInfo.REASON_USER_STOPPED -> "USER_STOPPED"
            ApplicationExitInfo.REASON_DEPENDENCY_DIED -> "DEPENDENCY_DIED"
            ApplicationExitInfo.REASON_OTHER -> "OTHER"
            // Some platform builds report additional reason codes not exposed in
            // this compileSdk's ApplicationExitInfo constants.
            14 -> "EXIT_OTHER"
            else -> latestRuntimeProcess.reason.toString()
        }

        val traceSnippet = runCatching {
            latestRuntimeProcess.traceInputStream?.bufferedReader()?.use {
                it.readText().take(1200)
            }
        }.getOrNull().orEmpty()

        val severity = when (latestRuntimeProcess.reason) {
            ApplicationExitInfo.REASON_SIGNALED,
            ApplicationExitInfo.REASON_CRASH,
            ApplicationExitInfo.REASON_CRASH_NATIVE,
            ApplicationExitInfo.REASON_ANR,
            ApplicationExitInfo.REASON_DEPENDENCY_DIED -> LogLevel.ERROR

            else -> LogLevel.WARN
        }

        val exitFields = mapOf(
            "tag" to tag,
            "pid" to latestRuntimeProcess.pid.toString(),
            "process" to (latestRuntimeProcess.processName ?: ""),
            "reason" to latestRuntimeProcess.reason.toString(),
            "reasonText" to reasonText,
            "status" to latestRuntimeProcess.status.toString(),
            "importance" to latestRuntimeProcess.importance.toString(),
            "timestamp" to latestRuntimeProcess.timestamp.toString(),
            "description" to (latestRuntimeProcess.description ?: ""),
            "traceSnippet" to traceSnippet
        )

        VexaLogger.log(
            level = severity,
            category = LogCategory.FAILURE,
            message = "Runtime process exit captured",
            fields = exitFields
        )
        val logcatPayload = "Runtime process exit captured $exitFields"
        when (severity) {
            LogLevel.ERROR -> android.util.Log.e(LOGCAT_TAG_RUNTIME_EXIT, logcatPayload)
            LogLevel.WARN -> android.util.Log.w(LOGCAT_TAG_RUNTIME_EXIT, logcatPayload)
            LogLevel.DEBUG -> android.util.Log.d(LOGCAT_TAG_RUNTIME_EXIT, logcatPayload)
            else -> android.util.Log.i(LOGCAT_TAG_RUNTIME_EXIT, logcatPayload)
        }
    }

    private fun sendStartRuntime(request: LaunchRequest) {
        try {
            // Native ELF and PE games share the same Vulkan texture-cache path.
            // A path digest also gives direct launches a stable, private identity.
            val textureKey = "native-" + java.security.MessageDigest.getInstance("SHA-256")
                .digest(request.executablePath.toByteArray(Charsets.UTF_8))
                .joinToString("") { "%02x".format(it) }
            val textureEnvironment = if (request.launchEnv.any { it.startsWith("VEXA_BCN_CACHE_DIR=") })
                emptyList() else ProtonLaunch.textureEnvironment(filesDir, applicationInfo.nativeLibraryDir, textureKey)
            val msg = Message.obtain(null, RuntimeIpc.MSG_START_RUNTIME).apply {
                replyTo = uiMessenger
                data = Bundle().apply {
                    putString(RuntimeIpc.KEY_EXECUTABLE, request.executablePath)
                    putString(RuntimeIpc.KEY_ROOTFS_PATH, request.rootfsPath)
                    putString(RuntimeIpc.KEY_THUNK_HOST_PATH, request.thunkHostPath)
                    putString(RuntimeIpc.KEY_THUNK_GUEST_PATH, request.thunkGuestPath)
                    putString(RuntimeIpc.KEY_WORKING_DIRECTORY, request.workingDirectory)
                    putString(RuntimeIpc.KEY_ARTIFACT_DIRECTORY, request.artifactDirectory)
                    putStringArrayList(RuntimeIpc.KEY_LAUNCH_ENV, ArrayList(textureEnvironment + request.launchEnv))
                    putStringArrayList(RuntimeIpc.KEY_LAUNCH_ARGS, ArrayList(request.launchArgs))
                }
            }
            checkNotNull(serviceMessenger) { "Runtime service is not connected" }.send(msg)
        } catch (failure: Exception) {
            VexaLogger.log(LogLevel.ERROR, LogCategory.FAILURE, "Could not submit game launch: ${failure.message}")
            reportGameFailure("The game service disconnected before launch. Try launching again. If it repeats, restart VEXA and check the logs.")
            closeGameActivity()
        }
    }

    private fun sendStopRuntime() {
        val msg = Message.obtain(
            null,
            RuntimeIpc.MSG_STOP_RUNTIME
        ).apply {
            replyTo = uiMessenger
        }
        runCatching {
            serviceMessenger?.send(msg)
        }
    }

    private fun sendSurfaceCreated(surface: Surface) {
        val msg = Message.obtain(
            null,
            RuntimeIpc.MSG_SURFACE_CREATED
        ).apply {
            replyTo = uiMessenger
            data = Bundle().apply {
                putParcelable(RuntimeIpc.KEY_SURFACE, surface)
            }
        }
        runCatching {
            serviceMessenger?.send(msg)
        }
    }

    private fun sendSurfaceChanged(surfaceFormat: Int, surfaceWidth: Int, surfaceHeight: Int) {
        val msg = Message.obtain(
            null,
            RuntimeIpc.MSG_SURFACE_CHANGED
        ).apply {
            replyTo = uiMessenger
            data = Bundle().apply {
                putInt(RuntimeIpc.KEY_SURFACE_FORMAT, surfaceFormat)
                putParcelable(RuntimeIpc.KEY_SURFACE, latestSurface)
                putInt(RuntimeIpc.KEY_SURFACE_WIDTH, surfaceWidth)
                putInt(RuntimeIpc.KEY_SURFACE_HEIGHT, surfaceHeight)
            }
        }
        runCatching {
            serviceMessenger?.send(msg)
        }
    }

    private fun sendSurfaceDestroyed() {
        val msg = Message.obtain(
            null,
            RuntimeIpc.MSG_SURFACE_DESTROYED
        ).apply {
            replyTo = uiMessenger
        }
        runCatching {
            serviceMessenger?.send(msg)
        }
    }

    private val runtimeConnection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            serviceMessenger = Messenger(service)
            runtimeBound = true
            runtimeConnectedAtMs = System.currentTimeMillis()
            bootConnected = true
            sendRegister()

            pendingLaunchRequest?.let { req ->
                if (proton != null) {
                    tryFinishProtonLaunch()
                } else if (tryLaunchWithSurface(req)) {
                    pendingLaunchRequest = null
                }
            }

            VexaLogger.log(
                level = LogLevel.INFO,
                category = LogCategory.BOOT,
                message = "Runtime service connected",
                fields = mapOf(
                    "uiPid" to Process.myPid().toString(),
                    "uiProcess" to android.app.Application.getProcessName()
                )
            )
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            runtimeBound = false
            serviceMessenger = null
            workerConnectionState = RuntimeIpc.WORKER_DISCONNECTED
            showLoading = false
            if (!isExiting) {
                reportGameFailure("The game session disconnected. Try launching again. If it repeats, restart VEXA and review the logs.")
                closeGameActivity()
            }
            VexaLogger.log(
                level = LogLevel.WARN,
                category = LogCategory.BOOT,
                message = "Runtime service disconnected"
            )
            Handler(Looper.getMainLooper()).post {
                logLatestRuntimeExitInfo("t0")
            }
            Handler(Looper.getMainLooper()).postDelayed({
                logLatestRuntimeExitInfo("t+500ms")
            }, 500)
            Handler(Looper.getMainLooper()).postDelayed({
                logLatestRuntimeExitInfo("t+1500ms")
            }, 1500)
        }

        override fun onBindingDied(name: ComponentName?) {
            runtimeBound = false
            serviceMessenger = null
            workerConnectionState = RuntimeIpc.WORKER_DISCONNECTED
            showLoading = false
            if (!isExiting) {
                reportGameFailure("The game session disconnected. Try launching again. If it repeats, restart VEXA and review the logs.")
                closeGameActivity()
            }
            VexaLogger.log(
                LogLevel.ERROR,
                LogCategory.BOOT,
                "Runtime service binding died"
            )

            Handler(Looper.getMainLooper()).post {
                logLatestRuntimeExitInfo("binding_died_t0")
            }
            Handler(Looper.getMainLooper()).postDelayed({
                logLatestRuntimeExitInfo("binding_died_t+500ms")
            }, 500)
            super.onBindingDied(name)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        volumeControlStream = android.media.AudioManager.STREAM_MUSIC
        VexaPrefs.init(this)
        statusId?.let { GameStatuses.set(it, GamePhase.Starting) }
        startForegroundService(Intent(this, RuntimeService::class.java).apply {
            action = "com.critical.vexaemulator.HEADLESS_START"
        })

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                // Back never closes the game. A KEYCODE_BACK already sent Escape
                // through dispatchKeyEvent; only gesture-style backs land here.
                if (SystemClock.uptimeMillis() - lastBackKeyTime < 1000) return
                val session = proton
                if (session != null) {
                    session.escape()
                    return
                }
                pad.onDirectKey(true, XKeys.ESCAPE)
                pad.onDirectKey(false, XKeys.ESCAPE)
                VexaLogger.log(
                    LogLevel.INFO,
                    LogCategory.ACTIVITY,
                    "Back press forwarded to guest as Escape",
                    mapOf("source" to "onBackPressedDispatcher"),
                )
            }
        })
        VexaLogger.log(
            level = LogLevel.INFO,
            category = LogCategory.ACTIVITY,
            message = "GameActivity onCreate started",
            fields = mapOf(
                "uiPid" to Process.myPid().toString(),
                "uiProcess" to android.app.Application.getProcessName()
            )
        )

        pad.onFaceKey = { down, keysym -> deliverPadKey(down, keysym, synth = true) }
        pad.onDirectKey = { down, keysym -> deliverPadKey(down, keysym, synth = false) }
        pad.onPadButton = { down, control -> writePointer(7, control, if (down) 1 else 0, 0) }
        pad.profile = PadProfiles.forProgram(intent.getStringExtra(EXTRA_PROGRAM_ID))
        pad.overlay = VexaPrefs.padFor(intent.getStringExtra(EXTRA_PROGRAM_ID).orEmpty())
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                while (true) {
                    pad.pump(surfaceWidth, surfaceHeight, padSink)
                    delay(32)
                }
            }
        }
        requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        requestHighestRefreshRate()
        hideSystemBars()
        VexaLogger.log(
            level = LogLevel.INFO,
            category = LogCategory.ACTIVITY,
            message = "GameActivity window configured",
            fields = mapOf(
                "orientation" to "sensorLandscape",
                "keepScreenOn" to "true"
            )
        )

        gameSurfaceView = SurfaceView(this).also { sv ->
            sv.setZOrderOnTop(false)
            sv.holder.addCallback(this)
            // Opaque lets SurfaceFlinger scan the guest buffer out directly instead of blending it every frame.
            sv.holder.setFormat(android.graphics.PixelFormat.OPAQUE)
            sv.isClickable = true
            sv.isFocusable = true
            sv.setOnTouchListener { _, event ->
                handleGameTouch(event)
                true
            }
        }
        VexaLogger.log(
            level = LogLevel.INFO,
            category = LogCategory.SURFACE,
            message = "SurfaceView object created",
            fields = mapOf(
                "viewHash" to gameSurfaceView.hashCode().toString()
            )
        )

        val program = com.critical.vexaemulator.guest.GuestCatalog.find(
            intent.getStringExtra(EXTRA_PROGRAM_ID).orEmpty()
        )
        presentedView = gameSurfaceView
        setContent {
            VexaEmulatorTheme(darkTheme = VexaPrefs.themeMode.resolveDark(), animate = true) {
                GameScreen(
                    gameView = presentedView ?: gameSurfaceView,
                    program = program,
                    proton = windowsGuest,
                    stats = gameStats,
                    runtimePid = lastRuntimePid,
                    workerConnectionState = workerConnectionState,
                    sessionStartMs = sessionStartMs,
                    bootStep = bootStep,
                    cloudDetail = cloudDetail,
                    onSkipSteam = if (steamSkipVisible) ::skipSteamSignIn else null,
                    cloudConflict = cloudConflict,
                    onCloudChoice = { picked ->
                        cloudChoice.complete(picked)
                        cloudConflict = null
                    },
                    surfaceSize = surfaceSizeLabel,
                    showLoading = showLoading,
                    showDebugMenu = showDebugMenu,
                    onToggleDebugMenu = { showDebugMenu = !showDebugMenu },
                    onToggleStretch = {
                        val id = intent.getStringExtra(EXTRA_PROGRAM_ID).orEmpty()
                        val next = !VexaPrefs.stretchFor(id)
                        VexaPrefs.updateStretchFor(id, next)
                        VexaPrefs.updateStretchFullscreen(next)
                        guestRootfs?.let { publishFitMode(it) }
                        (proton as? WineSession)?.stretch = next
                    },
                    onVsyncOff = { off ->
                        VexaPrefs.updateUncappedFor(intent.getStringExtra(EXTRA_PROGRAM_ID).orEmpty(), off)
                        guestRootfs?.let { publishVsync(it) }
                        if (windowsGuest) publishVsync(com.critical.vexaemulator.x11.ProtonVexa.vsyncFile(this))
                    },
                    hideFilters = hideFilters,
                    onHideFilters = { hideFilters = !hideFilters },
                    onBack = { closeGameActivity() },
                    onOverlayChange = { drawerOpen, keyboardOpen ->
                        uiDrawerOpen = drawerOpen
                        uiKeyboardOpen = keyboardOpen
                        if (mouseToUi()) releaseGuestMouse()
                    },
                    pad = pad,
                    onTypeChar = { ch ->
                        val session = proton
                        if (session != null) session.typeChar(ch) else typeGuestChar(ch)
                    },
                    onTypeKey = { keysym ->
                        val session = proton
                        if (session != null) session.tapKeysym(keysym) else tapGuestKey(keysym)
                    },
                )
            }
        }
        VexaLogger.log(
            level = LogLevel.INFO,
            category = LogCategory.SURFACE,
            message = "SurfaceView object attached"
        )
    }

    // Overlay state reported by GameScreen. While any UI layer is up the mouse
    // drives that UI; otherwise it bypasses Compose and goes to the guest.
    private var uiDrawerOpen = false
    private var uiKeyboardOpen = false
    private var mouseGestureToUi = false

    private fun mouseToUi(): Boolean =
        showLoading || showDebugMenu || cloudConflict != null || uiDrawerOpen || uiKeyboardOpen

    private fun backToUi(): Boolean = showDebugMenu || uiDrawerOpen || uiKeyboardOpen

    // The quick-panel edge handle (vertically centred on the right
    // edge) must stay reachable with a mouse while the game owns the pointer.
    private fun isOverEdgeHandle(event: MotionEvent): Boolean {
        val view = window.decorView
        val d = resources.displayMetrics.density
        return event.rawX >= view.width - EDGE_HANDLE_WIDTH.value * d &&
            kotlin.math.abs(event.rawY - view.height / 2f) <= EDGE_HANDLE_HEIGHT.value / 2f * d
    }

    // Buttons held when a UI layer opens would otherwise stay pressed in the guest.
    private fun releaseGuestMouse() {
        if (mouseButtons == 0) return
        for ((androidButton, xButton) in listOf(
            MotionEvent.BUTTON_PRIMARY to 1, MotionEvent.BUTTON_TERTIARY to 2,
            MotionEvent.BUTTON_SECONDARY to 3,
        )) {
            if (mouseButtons and androidButton != 0) writePointer(5, pad.aimX, pad.aimY, xButton shl 24)
        }
        mouseButtons = 0
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        if (event.isFromSource(android.view.InputDevice.SOURCE_MOUSE) && mouseToUi()) {
            return super.dispatchGenericMotionEvent(event)
        }
        if (proton == null && handlePhysicalMouse(event)) return true
        if (pad.onMotion(event)) return true
        return super.dispatchGenericMotionEvent(event)
    }

    override fun dispatchTouchEvent(event: MotionEvent): Boolean {
        // Compose's controller overlay otherwise consumes mouse drag events
        // before the SurfaceView's touch listener can forward them.
        if (event.isFromSource(android.view.InputDevice.SOURCE_MOUSE)) {
            if (event.actionMasked == MotionEvent.ACTION_DOWN) {
                mouseGestureToUi = mouseToUi() || isOverEdgeHandle(event)
            }
            val toUi = mouseGestureToUi
            if (event.actionMasked == MotionEvent.ACTION_UP || event.actionMasked == MotionEvent.ACTION_CANCEL) {
                mouseGestureToUi = false
            }
            if (!toUi && proton == null && handlePhysicalMouse(event)) return true
        }
        return super.dispatchTouchEvent(event)
    }

    private var mouseButtons = 0

    private fun handlePhysicalMouse(event: MotionEvent): Boolean {
        if (!event.isFromSource(android.view.InputDevice.SOURCE_MOUSE)) return false
        if (!::gameSurfaceView.isInitialized || surfaceWidth <= 0 || surfaceHeight <= 0) return false
        val location = IntArray(2)
        gameSurfaceView.getLocationOnScreen(location)
        val x = (event.rawX - location[0]).toInt().coerceIn(0, surfaceWidth - 1)
        val y = (event.rawY - location[1]).toInt().coerceIn(0, surfaceHeight - 1)
        gameSurfaceView.requestFocus()
        pad.aimX = x
        pad.aimY = y
        fun xMask(buttons: Int): Int =
            (if (buttons and MotionEvent.BUTTON_PRIMARY != 0) 256 else 0) or
            (if (buttons and MotionEvent.BUTTON_TERTIARY != 0) 512 else 0) or
            (if (buttons and MotionEvent.BUTTON_SECONDARY != 0) 1024 else 0)
        val buttons = when (event.actionMasked) {
            MotionEvent.ACTION_CANCEL, MotionEvent.ACTION_UP -> 0
            MotionEvent.ACTION_DOWN -> event.buttonState.takeIf { it != 0 } ?: MotionEvent.BUTTON_PRIMARY
            else -> event.buttonState
        }
        writePointer(6, x, y, xMask(mouseButtons))
        if (event.actionMasked == MotionEvent.ACTION_SCROLL) {
            // X11 wheel: button 4 up, 5 down. The guest maps only buttons 1-5.
            val v = event.getAxisValue(MotionEvent.AXIS_VSCROLL)
            if (v != 0f) {
                val wheel = if (v > 0f) 4 else 5
                writePointer(4, x, y, (wheel shl 24) or xMask(mouseButtons))
                writePointer(5, x, y, (wheel shl 24) or xMask(mouseButtons))
            }
            return true
        }
        for ((androidButton, xButton) in listOf(
            MotionEvent.BUTTON_PRIMARY to 1, MotionEvent.BUTTON_TERTIARY to 2,
            MotionEvent.BUTTON_SECONDARY to 3,
        )) {
            if ((mouseButtons xor buttons) and androidButton == 0) continue
            val down = buttons and androidButton != 0
            writePointer(if (down) 4 else 5, x, y, (xButton shl 24) or xMask(mouseButtons))
        }
        mouseButtons = buttons
        return true
    }

    private fun padSynthFlag(): Int =
        if (pad.profile.sendFallbackToSdl) 0 else PadCtl.SYNTH_FLAG

    private fun deliverPadKey(
        down: Boolean,
        keysym: Int,
        synth: Boolean,
    ) {
        val session = proton
        if (session != null) {
            if (!(controllerOnly && synth)) session.setKeysym(keysym, down)
            return
        }
        writePointer(if (down) 2 else 3, keysym, 0, if (synth) PadCtl.SYNTH_FLAG else 0)
    }

    private val padSink =
        object : PadSink {
            override fun pointer(
                type: Int,
                x: Int,
                y: Int,
                state: Int,
            ) {
                val session = proton
                if (session != null) {
                    if (!controllerOnly) session.pointer(type, x, y, state)
                    return
                }
                writePointer(
                    type,
                    x,
                    y,
                    state or
                        if (pad.profile.packedX11Pointer) PadCtl.SYNTH_FLAG else padSynthFlag(),
                )
            }

            override fun key(
                down: Boolean,
                keysym: Int,
            ) = deliverPadKey(down, keysym, synth = !pad.profile.sendFallbackToSdl)

            override fun directKey(
                down: Boolean,
                keysym: Int,
            ) = deliverPadKey(down, keysym, synth = false)

            override fun pad(
                control: Int,
                value: Int,
            ) = writePointer(7, control, value, 0)
        }

    @Volatile private var lastBackKeyTime = 0L

    // Gesture backs are handled by onBackPressedDispatcher above. Physical
    // key down/up events still need guest routing; calling the public inherited
    // dispatch method preserves normal UI delivery for keys we do not consume.
    @android.annotation.SuppressLint("GestureBackNavigation", "RestrictedApi")
    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        // Handle media volume before focused guest/Compose views can consume it.
        if (event.keyCode == KeyEvent.KEYCODE_VOLUME_UP ||
            event.keyCode == KeyEvent.KEYCODE_VOLUME_DOWN ||
            event.keyCode == KeyEvent.KEYCODE_VOLUME_MUTE
        ) {
            if (event.action == KeyEvent.ACTION_DOWN &&
                (event.keyCode != KeyEvent.KEYCODE_VOLUME_MUTE || event.repeatCount == 0)
            ) {
                val audio = getSystemService(android.media.AudioManager::class.java)
                val direction = when (event.keyCode) {
                    KeyEvent.KEYCODE_VOLUME_UP -> android.media.AudioManager.ADJUST_RAISE
                    KeyEvent.KEYCODE_VOLUME_DOWN -> android.media.AudioManager.ADJUST_LOWER
                    else -> android.media.AudioManager.ADJUST_TOGGLE_MUTE
                }
                audio?.adjustStreamVolume(android.media.AudioManager.STREAM_MUSIC, direction,
                    android.media.AudioManager.FLAG_SHOW_UI)
            }
            return true
        }
        Log.i(
            "VEXA-PAD",
            "key code=${event.keyCode} action=${event.action} " +
                "src=0x${Integer.toHexString(event.source)} " +
                "dev=0x${event.device?.sources?.let { Integer.toHexString(it) }}"
        )
        // Back closes the top UI layer (Compose BackHandlers) before it reaches the guest.
        if (event.keyCode == KeyEvent.KEYCODE_BACK && backToUi()) {
            return super.dispatchKeyEvent(event)
        }
        // The debug console has a search field; physical keys belong to it.
        if (showDebugMenu && GuestKeyboard.isKeyboardSource(event)) {
            return super.dispatchKeyEvent(event)
        }
        val session = proton
        if (session != null && !backToUi()) {
            // Gamepad buttons 96-110 are missing from Lorie's key table. GuestPad
            // turns them into WASD and the other fallback keysyms first.
            if (pad.onKey(event, padSink)) return true
            if (event.keyCode == KeyEvent.KEYCODE_BACK && event.action == KeyEvent.ACTION_DOWN) {
                lastBackKeyTime = event.eventTime
            }
            val down = event.action == KeyEvent.ACTION_DOWN
            if (down && event.repeatCount > 0) return true
            session.key(event.keyCode, down)
            return true
        }
        if (event.keyCode == KeyEvent.KEYCODE_BACK) {
            if (event.action == KeyEvent.ACTION_DOWN) {
                lastBackKeyTime = event.eventTime
            }
            if (!pad.onKey(event, padSink) && !forwardKeyboardEvent(event)) {
                pad.onDirectKey(event.action == KeyEvent.ACTION_DOWN, XKeys.ESCAPE)
            }
            return true
        }
        if (pad.onKey(event, padSink)) {
            return true
        }
        if (forwardKeyboardEvent(event)) {
            return true
        }
        return super.dispatchKeyEvent(event)
    }

    private fun forwardKeyboardEvent(event: KeyEvent): Boolean {
        if (!GuestKeyboard.isKeyboardSource(event)) return false
        if (event.action == KeyEvent.ACTION_DOWN && event.repeatCount > 0) return true
        val keysym = GuestKeyboard.keysym(event.keyCode)
        if (keysym == 0) return false
        writePointer(if (event.action == KeyEvent.ACTION_DOWN) 2 else 3, keysym, 0, 0)
        return true
    }

    private fun tapGuestKey(keysym: Int) {
        writePointer(2, keysym, 0, 0)
        writePointer(3, keysym, 0, 0)
    }

    private fun typeGuestChar(ch: Char) {
        val plan = guestKeyPlan(ch) ?: return
        if (plan.shift) writePointer(2, XKeys.SHIFT_L, 0, 0)
        tapGuestKey(plan.keysym)
        if (plan.shift) writePointer(3, XKeys.SHIFT_L, 0, 0)
    }

    // Guests present through eglSwapBuffers, so the display rate caps their frame rate.
    private fun requestHighestRefreshRate() {
        val display = display ?: return
        val current = display.mode
        val best = display.supportedModes
            .filter { it.physicalWidth == current.physicalWidth && it.physicalHeight == current.physicalHeight }
            .maxByOrNull { it.refreshRate } ?: return
        window.attributes = window.attributes.apply {
            preferredDisplayModeId = best.modeId
            preferredRefreshRate = best.refreshRate
        }
        VexaLogger.log(
            LogLevel.INFO,
            LogCategory.ACTIVITY,
            "Requested display mode",
            mapOf("modeId" to best.modeId.toString(), "refreshRate" to best.refreshRate.toString())
        )
    }

    override fun onStart() {
        super.onStart()
        if (!runtimeBound) {
            val intent = Intent(this, RuntimeService::class.java)
            // BIND_IMPORTANT gives :runtime this top-app activity's scheduling group.
            // RuntimeService binds the worker with BIND_IMPORTANT too, so the guest
            // runs in the top-app cpuset (big cores, top-app boost) instead of
            // inheriting the default group of a foreground service.
            bindService(intent, runtimeConnection, Context.BIND_AUTO_CREATE or Context.BIND_IMPORTANT)
        }
    }

    override fun onResume() {
        super.onResume()
        hideSystemBars()
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        if (proton != null) return
        latestSurface = holder.surface
        VexaLogger.log(
            level = LogLevel.INFO,
            category = LogCategory.SURFACE,
            message = "Game Surface is being created..."
        )
        // Rotation (landscape <-> reverse landscape) and returning from background
        // recreate the Surface; hand the new one to the running guest.
        if (runtimeStarted) {
            sendSurfaceCreated(holder.surface)
            return
        }
        val program = com.critical.vexaemulator.guest.GuestCatalog.find(
            intent.getStringExtra(EXTRA_PROGRAM_ID).orEmpty()
        )
        if (program == null && intent.getBooleanExtra(EXTRA_DIRECT_LAUNCH, false)) {
            if (guestLaunchStarted) return
            guestLaunchStarted = true
            lifecycleScope.launch {
                val direct = try {
                    withContext(Dispatchers.IO) {
                        // Direct launches bypass GuestInstaller.install, including
                        // its APK payload refresh. Never reuse stale thunk assets.
                        com.critical.vexaemulator.guest.GuestInstaller.ensureRuntime(this@GameActivity)
                        directLaunchRequest()
                    }
                } catch (error: CancellationException) {
                    throw error
                } catch (error: Exception) {
                    VexaLogger.log(LogLevel.ERROR, LogCategory.FAILURE, "Invalid Steam launch: ${error.message}")
                    reportGameFailure("Game preparation failed. Check available storage and game settings, then try again. Logs contain the technical details.")
                    finish()
                    return@launch
                } ?: return@launch
                if (isExiting) return@launch
                if (ProtonLaunch.isWindowsExecutable(direct)) {
                    startWindowsGuest(direct)
                    return@launch
                }
                if (!runtimeBound || serviceMessenger == null || !tryLaunchWithSurface(direct))
                    pendingLaunchRequest = direct
            }
            return
        }
        if (program == null) {
            VexaLogger.log(
                LogLevel.ERROR,
                LogCategory.FAILURE,
                "No program selected"
            )
            return
        }
        if (guestLaunchStarted) return
        guestLaunchStarted = true
        lifecycleScope.launch {
            val isEpic = program.env.any { it.startsWith("VEXA_EPIC_APP=") }
            val steamAppId = if (isEpic) "" else program.env.firstOrNull { it.startsWith("SteamAppId=") }
                ?.substringAfter("=")
                ?.takeIf { id -> id.toLongOrNull()?.let { it > 0L } == true }
                .orEmpty()
            if (steamAppId.isNotEmpty()) {
                cloudDetail = "signing in to Steam"
                steamSkipVisible = false
                steamSignInSkipped.set(false)
                VexaLogger.log(LogLevel.INFO, LogCategory.BOOT, "Reading Steam session")
                val signIn = async(Dispatchers.IO) { SteamLink.ensureOnline(this@GameActivity) }
                steamSignInJob = signIn
                val skipWatch = launch {
                    delay(5_000)
                    if (signIn.isActive) steamSkipVisible = true
                }
                val session = try {
                    signIn.await()
                } catch (error: CancellationException) {
                    if (!steamSignInSkipped.get()) throw error
                    null
                } finally {
                    skipWatch.cancel()
                    steamSignInJob = null
                    steamSkipVisible = false
                }
                if (steamSignInSkipped.get()) {
                    cloudDetail = "Steam sign-in skipped"
                    VexaLogger.log(LogLevel.INFO, LogCategory.BOOT, "Steam sign-in skipped")
                } else if (session == null) {
                    VexaLogger.log(
                        LogLevel.WARN,
                        LogCategory.BOOT,
                        "Steam session file is missing or the account did not connect",
                    )
                }
            }
            val request = try {
                val installed = com.critical.vexaemulator.guest.GuestInstaller.install(this@GameActivity, program)
                if (program.id == "megabonk") {
                    val selected = intent.getStringExtra(EXTRA_GRAPHICS_BACKEND)
                        ?: if (VexaPrefs.vulkanFor(program.id)) "vulkan" else null
                    val env = if (selected == null) installed.launchEnv else
                        installed.launchEnv.filterNot {
                            it.startsWith("${com.critical.vexaemulator.guest.MegabonkGraphics.ENV}=")
                        } + "${com.critical.vexaemulator.guest.MegabonkGraphics.ENV}=$selected"
                    com.critical.vexaemulator.guest.MegabonkGraphics.apply(installed.copy(launchEnv = env))
                }
                else installed
            } catch (t: Throwable) {
                VexaLogger.log(
                    level = LogLevel.ERROR,
                    category = LogCategory.FAILURE,
                    message = "Guest install failed: ${t.message}",
                    fields = mapOf("id" to program.id)
                )
                reportGameFailure("Game files could not be prepared. Check free storage and the selected executable, then retry. Open logs for details.")
                finish()
                return@launch
            }.let { request ->
                val extra = intent.getStringArrayExtra(EXTRA_EXTRA_ENV)?.toList().orEmpty()
                val driver = if (VexaPrefs.wineDriverFor(program.id)) listOf("VEXA_GRAPHICS_DRIVER=vexa") else emptyList()
                val client = if (!ProtonLaunch.isWindowsExecutable(request)) emptyList() else
                    com.critical.vexaemulator.steam.SteamClientHost.choice(program, VexaPrefs.steamClientFor(program.id))
                request.copy(launchEnv = request.launchEnv + driver + client + extra)
            }
            if (ProtonLaunch.isWindowsExecutable(request)) {
                startWindowsGuest(request)
                return@launch
            }
            bootInstalled = true
            val cloudAppId = steamAppId.toIntOrNull()
            if (cloudAppId != null) {
                val home = request.launchEnv.firstOrNull { it.startsWith("HOME=") }
                    ?.substringAfter("=")?.let(::JFile)
                    ?: JFile(request.workingDirectory)
                val game = com.critical.vexaemulator.steam.CloudGame(
                    cloudAppId, home, com.critical.vexaemulator.guest.CustomGuestStore.guestDir(this@GameActivity, program.id))
                val result = com.critical.vexaemulator.steam.SteamCloudSync.pull(
                    this@GameActivity, game,
                    onProgress = { cloudDetail = it },
                    onConflict = { conflicts ->
                        cloudDetail = "save conflict, waiting for choice"
                        cloudConflict = conflicts
                        cloudChoice.await().also { cloudConflict = null }
                    },
                )
                if (!isExiting) cloudGame = game
                cloudDetail = result.summary()
            }
            bootCloudDone = true
            VexaLogger.log(
                level = LogLevel.INFO,
                category = LogCategory.BOOT,
                message = "Launching ${program.title}",
                fields = mapOf(
                    "id" to program.id,
                    "executable" to request.executablePath,
                    "args" to request.launchArgs.joinToString(" "),
                )
            )
            startGuestOutputTail(java.io.File(request.artifactDirectory))
            launch {
                delay(12000)
                if (showLoading) {
                    showLoading = false
                    VexaLogger.log(
                        LogLevel.WARN,
                        LogCategory.ACTIVITY,
                        "Loading overlay dismissed by watchdog timeout"
                    )
                }
            }
            if (!runtimeBound || serviceMessenger == null) {
                pendingLaunchRequest = request
                VexaLogger.log(
                    level = LogLevel.WARN,
                    category = LogCategory.BOOT,
                    message = "Runtime service not bound yet; launch queued",
                    fields = mapOf(
                        "code" to "-100"
                    )
                )
                return@launch
            }

            if (!tryLaunchWithSurface(request)) {
                pendingLaunchRequest = request
                return@launch
            }
            VexaLogger.log(
                level = LogLevel.INFO,
                category = LogCategory.SURFACE,
                message = "Game Surface successfully created"
            )
        }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (proton != null) return
        latestSurface = holder.surface
        surfaceWidth = width
        surfaceHeight = height
        if (width > height) {
            requestHighestRefreshRate()
        }
        sendSurfaceChanged(format, width, height)

        pendingLaunchRequest?.let { req ->
            if (runtimeBound && tryLaunchWithSurface(req)) {
                pendingLaunchRequest = null
            }
        }
        VexaLogger.log(
            level = LogLevel.INFO,
            category = LogCategory.SURFACE,
            message = "Game Surface has changed:",
            fields = mapOf(
                "format" to format.toString(),
                "width" to width.toString(),
                "height" to height.toString()
            )
        )
        // RuntimeBridge.onRuntimeSurfaceChanged(width, height) replace this with actual sendSurfaceChanged() later from RuntimeService.kt or make the game control it.
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        if (proton != null) {
            latestSurface = null
            return
        }
        VexaLogger.log(
            level = LogLevel.INFO,
            category = LogCategory.SURFACE,
            message = "Game Surface destroy callback received...",
            fields = mapOf(
                "surfaceHash" to holder.surface.hashCode().toString(),
                "isValid" to holder.surface.isValid.toString()
            )
        )
        latestSurface = null
        sendSurfaceDestroyed()

        VexaLogger.log(
            level = LogLevel.INFO,
            category = LogCategory.SURFACE,
            message = "Game Surface destroy after surface teardown by request",
            fields = mapOf(
                "surfaceHash" to holder.surface.hashCode().toString(),
                "isValid" to holder.surface.isValid.toString()
            )
        )
    }

    // Stay bound while backgrounded: dropping the last binding destroys the runtime
    // service and kills the guest. The foreground service keeps the process alive.
    override fun onStop() {
        super.onStop()
    }

    override fun onDestroy() {
        if (!isChangingConfigurations) com.critical.vexaemulator.x11.ShaderPreparation.cancel()
        if (isFinishing) statusId?.let { GameStatuses.endSession(it) }
        if (proton != null) {
            sendStopRuntime()
            releaseProton()
        }
        runCatching { pointerOut?.close() }
        pointerOut = null
        if (runtimeBound) {
            sendUnregister()
            runCatching {
                unbindService(runtimeConnection)
            }
            runtimeBound = false
        }
        if (isFinishing) uploadCloudSaves()
        super.onDestroy()
    }

    private fun startGuestOutputTail(artifactDir: java.io.File) {
        lifecycleScope.launch(Dispatchers.IO) {
            val stdout = java.io.File(artifactDir, "guest_stdout.log")
            val stderr = java.io.File(artifactDir, "fex_stderr.log")
            var stdoutPos = 0L
            var stderrPos = 0L
            repeat(40) {
                stdoutPos = publishNewLines(stdout, stdoutPos, "guest stdout")
                stderrPos = publishNewLines(stderr, stderrPos, "guest stderr")
                delay(500)
            }
        }
    }

    private suspend fun publishNewLines(file: java.io.File, position: Long, label: String): Long {
        if (!file.exists()) return position
        val length = file.length()
        if (length <= position) return position
        val chunk = try {
            withContext(Dispatchers.IO) {
                java.io.RandomAccessFile(file, "r").use { raf ->
                    raf.seek(position)
                    val size = (length - position).coerceAtMost(65536L).toInt()
                    val bytes = ByteArray(size)
                    val read = raf.read(bytes)
                    if (read <= 0) return@use null
                    // Stop at the last newline so a line (or a UTF-8 sequence)
                    // split across reads is published once, whole, next time.
                    var end = read
                    while (end > 0 && bytes[end - 1] != '\n'.code.toByte()) end--
                    if (end == 0) end = if (read == size && size == 65536) read else return@use null
                    end to String(bytes, 0, end, Charsets.UTF_8)
                }
            }
        } catch (_: Exception) {
            null
        } ?: return position
        val (read, text) = chunk
        if (showLoading && !steamStarting) {
            withContext(Dispatchers.Main.immediate) { showLoading = false }
        }
        text.lineSequence().map { it.trimEnd() }.filter { it.isNotEmpty() }.forEach { line ->
            VexaLogger.log(LogLevel.INFO, LogCategory.RUNTIME, "$label: $line")
        }
        return position + read
    }

    private suspend fun startWindowsGuest(request: LaunchRequest) {
        val prepared =
            try {
                withContext(Dispatchers.IO) { ProtonLaunch.prepare(this@GameActivity, request, intent.getStringExtra(EXTRA_PROGRAM_ID)) }
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (failure: Throwable) {
                VexaLogger.log(
                    LogLevel.ERROR,
                    LogCategory.FAILURE,
                    "Windows launch failed: ${failure.message}",
                )
                reportGameFailure(failure.message?.takeIf {
                    failure is com.critical.vexaemulator.steam.SteamClientException ||
                        failure is com.critical.vexaemulator.epic.EpicException
                } ?: "The Windows game could not be prepared. Check the game files and settings, then try again. Open logs for details.")
                finish()
                return
            }
        windowsGuest = true
        wineController = com.critical.vexaemulator.x11.ProtonVexa.padFile(this)
        controllerOnly = !pad.profile.sendFallbackToSdl &&
            !VexaPrefs.padKeysFor(intent.getStringExtra(EXTRA_PROGRAM_ID).orEmpty())
        publishVsync(com.critical.vexaemulator.x11.ProtonVexa.vsyncFile(this))
        cloudDetail = null
        bootInstalled = true
        bootLandscape = true
        surfaceSizeLabel = "${ProtonLaunch.SCREEN_WIDTH}×${ProtonLaunch.SCREEN_HEIGHT}"
        protonRequest = prepared
        val onFailed = { message: String ->
            VexaLogger.log(LogLevel.ERROR, LogCategory.FAILURE, message)
            reportGameFailure("The game display could not start. Try again or review graphics settings. Open logs for details.")
            closeGameActivity()
        }
        val session: GameSession =
            if ("VEXA_GRAPHICS_DRIVER=vexa" in prepared.launchEnv) {
                WineSession(this, VexaPrefs.stretchFor(intent.getStringExtra(EXTRA_PROGRAM_ID).orEmpty()),
                    com.critical.vexaemulator.steam.SteamClientHost.isUsedBy(prepared.launchEnv), { tryFinishProtonLaunch() }, onFailed)
            } else ProtonSession(this, { tryFinishProtonLaunch() }, onFailed)
        proton = session
        presentedView = session.view
        session.start(JFile(prepared.rootfsPath))
        startGuestOutputTail(JFile(prepared.artifactDirectory))
        lifecycleScope.launch {
            delay(12000)
            if (showLoading && !steamStarting) {
                showLoading = false
                VexaLogger.log(
                    LogLevel.WARN,
                    LogCategory.ACTIVITY,
                    "Loading overlay dismissed by watchdog timeout",
                )
            }
        }
        if (serviceMessenger == null) pendingLaunchRequest = prepared
        tryFinishProtonLaunch()
    }

    private fun tryFinishProtonLaunch() {
        if (runtimeStarted) return
        val session = proton ?: return
        val request = protonRequest ?: return
        if (!session.rendererReady || serviceMessenger == null) {
            pendingLaunchRequest = request
            return
        }
        pendingLaunchRequest = null
        bootPublished = true
        runtimeStarted = true
        sendStartRuntime(request)
        bootStarted = true
        session.view.requestFocus()
        if (com.critical.vexaemulator.steam.SteamClientHost.isUsedBy(request.launchEnv)) startSteamClient()
        lifecycleScope.launch {
            delay(450)
            while (steamStarting) delay(250)
            showLoading = false
            session.view.requestFocus()
        }
    }

    /** The game's session waits for this. Its X server is up by now, which the client needs. */
    private fun startSteamClient() {
        steamStarting = true
        cloudDetail = "Signing in to your account"
        lifecycleScope.launch {
            try {
                com.critical.vexaemulator.steam.SteamClientHost.start(applicationContext)
                steamReady = true
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (failure: Throwable) {
                VexaLogger.log(LogLevel.ERROR, LogCategory.FAILURE, "Steam client failed: ${failure.message}")
                reportGameFailure((failure as? com.critical.vexaemulator.steam.SteamClientException)?.message
                    ?: "The Steam client could not start. Try again, or open logs for details.")
                closeGameActivity()
            } finally {
                steamStarting = false
            }
        }
    }

    private fun releaseProton() {
        protonRequest?.let {
            if (com.critical.vexaemulator.steam.SteamClientHost.isUsedBy(it.launchEnv)) {
                val app = applicationContext
                kotlin.concurrent.thread { com.critical.vexaemulator.steam.SteamClientHost.stop(app) }
            }
        }
        proton?.release()
        proton = null
        protonRequest = null
    }

    private fun hideSystemBars() {
        WindowCompat.setDecorFitsSystemWindows(window, false)

        val controller = WindowCompat.getInsetsController(window, window.decorView)
            ?: return
        controller.systemBarsBehavior =
            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        controller.hide(WindowInsetsCompat.Type.systemBars())
    }
}


@Composable
private fun GameScreen(
    gameView: View,
    program: GuestProgram?,
    proton: Boolean,
    stats: com.critical.vexaemulator.runtime.GameStats,
    runtimePid: Int?,
    workerConnectionState: Int,
    sessionStartMs: Long,
    bootStep: Int,
    cloudDetail: String?,
    onSkipSteam: (() -> Unit)?,
    cloudConflict: List<com.critical.vexaemulator.steam.CloudConflict>?,
    onCloudChoice: (Map<String, com.critical.vexaemulator.steam.CloudChoice>) -> Unit,
    surfaceSize: String?,
    showLoading: Boolean,
    showDebugMenu: Boolean,
    onToggleDebugMenu: () -> Unit,
    hideFilters: Boolean,
    onHideFilters: () -> Unit,
    onBack: () -> Unit,
    onOverlayChange: (drawerOpen: Boolean, keyboardOpen: Boolean) -> Unit,
    onToggleStretch: () -> Unit,
    onVsyncOff: (Boolean) -> Unit,
    pad: GuestPadState,
    onTypeChar: (Char) -> Unit,
    onTypeKey: (Int) -> Unit,
) {
    val c = VexaTheme.colors

    // Quick panel: 0 = closed, 1 = open. Dragged by the edge handle, settles with a spring.
    val scope = rememberCoroutineScope()
    val haptics = rememberHaptics()
    val density = LocalDensity.current
    val panelWidthPx = with(density) { 320.dp.toPx() }
    val drawer = remember { Animatable(0f) }
    var debugLevels by remember { mutableStateOf(setOf<LogLevel>()) }
    var keyboardOpen by remember { mutableStateOf(false) }
    var vsyncOff by remember(program?.id) { mutableStateOf(VexaPrefs.uncappedFor(program?.id.orEmpty())) }
    val openDebug: (Set<LogLevel>) -> Unit = { levels ->
        scope.launch { drawer.snapTo(0f) }
        debugLevels = levels
        if (levels.isNotEmpty() && hideFilters) onHideFilters()
        onToggleDebugMenu()
    }
    val settle: (Boolean) -> Unit = { open ->
        scope.launch {
            drawer.animateTo(if (open) 1f else 0f, spring(dampingRatio = 0.82f, stiffness = 380f))
        }
        if (open) haptics.confirm()
    }
    val drawerOpen by remember { derivedStateOf { drawer.value > 0f || drawer.targetValue > 0f } }
    SideEffect { onOverlayChange(drawerOpen, keyboardOpen) }
    // Later handlers win: the debug console closes first, then the keyboard, then the panel.
    BackHandler(enabled = drawerOpen && !showDebugMenu) { settle(false) }
    BackHandler(enabled = keyboardOpen && !showDebugMenu) { keyboardOpen = false }
    BackHandler(enabled = showDebugMenu) { onToggleDebugMenu() }

    Box(modifier = Modifier.fillMaxSize().background(VoidColors.bgBase)) {
        key(gameView) {
            AndroidView(
                factory = { gameView },
                modifier = Modifier.fillMaxSize(),
            )
        }
        if (!showLoading) {
            GuestPadOverlay(pad)
            if (VexaPrefs.gameStats) {
                // Bottom center: no touch button is there.
                com.critical.vexaemulator.ui.GameStatsLine(stats, Modifier.align(Alignment.BottomCenter).padding(bottom = 6.dp))
            }
        }

        if (!showLoading && !showDebugMenu) {
            val open = drawer.value
            if (open > 0f) {
                Box(
                    Modifier
                        .fillMaxSize()
                        .graphicsLayer { alpha = open }
                        .background(c.scrim)
                        .pointerInput(Unit) { detectTapGestures { settle(false) } },
                )
            }
            Box(
                Modifier
                    .align(Alignment.CenterEnd)
                    .graphicsLayer { translationX = (1f - drawer.value) * panelWidthPx }
                    .pointerInput(Unit) {
                        detectHorizontalDragGestures(
                            onDragEnd = { settle(drawer.value > 0.6f) },
                            onDragCancel = { settle(drawer.value > 0.6f) },
                        ) { change, dx ->
                            change.consume()
                            scope.launch { drawer.snapTo((drawer.value - dx / panelWidthPx).coerceIn(0f, 1f)) }
                        }
                    },
            ) {
                if (open > 0f) {
                    QuickPanelWithLogs(
                        program = program,
                        runtimePid = runtimePid,
                        workerConnectionState = workerConnectionState,
                        sessionStartMs = sessionStartMs,
                        onOpenDebug = { openDebug(emptySet()) },
                        onOpenLogs = openDebug,
                        onExit = onBack,
                        padOn = pad.overlay,
                        onTogglePad = {
                            pad.overlay = !pad.overlay
                            val id = program?.id.orEmpty()
                            VexaPrefs.updatePadFor(id, pad.overlay)
                            VexaPrefs.updatePadOverlay(pad.overlay)
                        },
                        stretchOn = VexaPrefs.stretchFor(program?.id.orEmpty()),
                        onToggleStretch = onToggleStretch,
                        vsyncOff = vsyncOff,
                        onVsyncOff = { off ->
                            vsyncOff = off
                            onVsyncOff(off)
                        },
                        statsOn = VexaPrefs.gameStats,
                        onStats = VexaPrefs::updateGameStats,
                        onOpenKeyboard = {
                            settle(false)
                            keyboardOpen = true
                        },
                    )
                }
            }
            if (keyboardOpen) {
                FloatingKeyboard(
                    onChar = onTypeChar,
                    onKeysym = onTypeKey,
                    onClose = { keyboardOpen = false },
                    modifier = Modifier.align(Alignment.BottomCenter).padding(bottom = 12.dp),
                )
            }
            EdgeHandle(
                open = open,
                onDrag = { dx -> scope.launch { drawer.snapTo((drawer.value - dx / panelWidthPx).coerceIn(0f, 1f)) } },
                onDragEnd = { settle(drawer.value > 0.3f) },
                // A tap only closes: opening takes a swipe, so a stray touch does nothing.
                onTap = { if (drawer.value > 0.5f) settle(false) },
                modifier = Modifier
                    .align(Alignment.CenterEnd)
                    .graphicsLayer { translationX = -drawer.value * panelWidthPx },
            )
        }

        AnimatedVisibility(
            visible = showLoading,
            enter = fadeIn(tween(450)),
            exit = fadeOut(tween(450)) + scaleOut(targetScale = 1.04f, animationSpec = tween(450)),
        ) {
            // Collected here, not in GameScreen: log flushes must not recompose
            // the whole game screen while playing.
            val lastMessage by LogStore.entries.collectAsState()
            val shaderMessage by com.critical.vexaemulator.x11.ShaderPreparation.progress.collectAsState()
            val preparingShaders by com.critical.vexaemulator.x11.ShaderPreparation.isPreparing.collectAsState()
            GameLoadingOverlay(
                program = program,
                step = bootStep,
                surfaceSize = surfaceSize,
                lastMessage = shaderMessage ?: lastMessage.lastOrNull()?.message,
                shaderPreparation = if (preparingShaders) shaderMessage else null,
                cloudDetail = cloudDetail,
                proton = proton,
                onSkip = onSkipSteam,
                onDebug = { openDebug(emptySet()) },
                onClose = onBack,
            )
        }

        cloudConflict?.let { conflicts ->
            CloudConflictDialog(conflicts, onChoice = onCloudChoice)
        }

        AnimatedVisibility(
            visible = showDebugMenu,
            enter = fadeIn(tween(VexaMotion.MEDIUM)) +
                scaleIn(initialScale = 0.4f, transformOrigin = TransformOrigin(1f, 0.5f), animationSpec = tween(VexaMotion.MEDIUM, easing = VexaMotion.Emphasized)) +
                slideInHorizontally(tween(VexaMotion.MEDIUM, easing = VexaMotion.Emphasized)) { it / 5 },
            exit = fadeOut(tween(240)) +
                scaleOut(targetScale = 0.15f, transformOrigin = TransformOrigin(1f, 0.5f), animationSpec = tween(280, easing = VexaMotion.Emphasized)) +
                slideOutHorizontally(tween(280, easing = VexaMotion.Emphasized)) { it / 3 },
        ) {
            GameDebugPanel(
                hideFilters = hideFilters,
                onClose = onToggleDebugMenu,
                onHideFilters = onHideFilters,
                subtitle = listOfNotNull(program?.id, runtimePid?.let { "pid $it" }).joinToString(" · ").ifEmpty { null },
                initialLevels = debugLevels,
            )
        }
    }
}

// Own recomposition scope for the log subscription; see GameLoadingOverlay above.
@Composable
private fun QuickPanelWithLogs(
    program: GuestProgram?,
    runtimePid: Int?,
    workerConnectionState: Int,
    sessionStartMs: Long,
    onOpenDebug: () -> Unit,
    onOpenLogs: (Set<com.critical.vexaemulator.logging.LogLevel>) -> Unit,
    onExit: () -> Unit,
    padOn: Boolean,
    onTogglePad: () -> Unit,
    stretchOn: Boolean,
    onToggleStretch: () -> Unit,
    vsyncOff: Boolean,
    onVsyncOff: ((Boolean) -> Unit)?,
    statsOn: Boolean,
    onStats: (Boolean) -> Unit,
    onOpenKeyboard: () -> Unit,
) {
    val entries by LogStore.entries.collectAsState()
    QuickPanel(
        program = program,
        runtimePid = runtimePid,
        workerConnectionState = workerConnectionState,
        sessionStartMs = sessionStartMs,
        entries = entries,
        onOpenDebug = onOpenDebug,
        onOpenLogs = onOpenLogs,
        onExit = onExit,
        padOn = padOn,
        onTogglePad = onTogglePad,
        stretchOn = stretchOn,
        onToggleStretch = onToggleStretch,
        vsyncOff = vsyncOff,
        onVsyncOff = onVsyncOff,
        statsOn = statsOn,
        onStats = onStats,
        onOpenKeyboard = onOpenKeyboard,
    )
}
