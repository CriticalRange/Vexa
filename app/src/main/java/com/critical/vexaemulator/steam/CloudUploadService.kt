package com.critical.vexaemulator.steam

import android.app.ActivityManager
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.os.IBinder
import android.widget.Toast
import com.critical.vexaemulator.MainActivity
import com.critical.vexaemulator.logging.LogCategory
import com.critical.vexaemulator.logging.LogLevel
import com.critical.vexaemulator.logging.VexaLogger
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import java.io.File

/** Sends a closed game's changed saves to Steam Cloud, also when the app is left right after playing. */
class CloudUploadService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private var running = 0
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel("steam-cloud", "Steam Cloud", NotificationManager.IMPORTANCE_LOW))
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        startForeground(33, Notification.Builder(this, "steam-cloud")
            .setSmallIcon(android.R.drawable.stat_sys_upload).setContentTitle("Steam Cloud")
            .setContentText("Uploading your saves.")
            .setContentIntent(open).setOngoing(true).setProgress(0, 0, true).build())
        val appId = intent?.getIntExtra(APP_ID, 0) ?: 0
        val home = intent?.getStringExtra(HOME)
        val gameDir = intent?.getStringExtra(GAME_DIR)
        running++
        scope.launch {
            try {
                if (appId > 0 && home != null && gameDir != null) upload(CloudGame(appId, File(home), File(gameDir)))
            } finally {
                if (--running == 0) {
                    stopForeground(STOP_FOREGROUND_REMOVE)
                    stopSelf()
                }
            }
        }
        return START_NOT_STICKY
    }

    private suspend fun upload(game: CloudGame) {
        // A save may still be half written until the game's process is gone.
        val closed = withTimeoutOrNull(20_000) { while (gameProcessAlive()) delay(200); true } ?: false
        val result = if (!closed) CloudSyncResult(skipped = "the game is still closing, saves are only on this device")
        else withTimeoutOrNull(180_000) {
            runCatching { SteamLink.ensureOnline(this@CloudUploadService) }
            SteamCloudSync.push(this@CloudUploadService, game)
        } ?: CloudSyncResult(skipped = "cloud timed out, saves are only on this device")
        VexaLogger.log(LogLevel.INFO, LogCategory.ACTIVITY, "Steam Cloud after playing", mapOf("result" to result.summary()))
        val message = when {
            result.skipped != null -> result.skipped
            result.failed > 0 -> "${result.failed} save(s) could not be uploaded"
            result.conflicts > 0 -> "${result.conflicts} save(s) also changed in the cloud, choose at next launch"
            result.uploaded > 0 -> "${result.uploaded} save(s) uploaded"
            else -> null
        } ?: return
        Toast.makeText(this, "Steam Cloud: $message", Toast.LENGTH_LONG).show()
    }

    private fun gameProcessAlive(): Boolean =
        getSystemService(ActivityManager::class.java).runningAppProcesses.orEmpty()
            .any { it.processName.endsWith(":runtime_worker") }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        private const val APP_ID = "appId"
        private const val HOME = "home"
        private const val GAME_DIR = "gameDir"

        fun start(context: Context, game: CloudGame) {
            runCatching {
                context.startForegroundService(Intent(context, CloudUploadService::class.java)
                    .putExtra(APP_ID, game.appId).putExtra(HOME, game.home.path).putExtra(GAME_DIR, game.gameDir.path))
            }.onFailure {
                VexaLogger.log(LogLevel.WARN, LogCategory.ACTIVITY, "Steam Cloud upload not started",
                    mapOf("error" to it.javaClass.simpleName))
            }
        }
    }
}
