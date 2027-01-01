package com.critical.vexaemulator.steam.library

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.os.IBinder
import android.util.Log
import com.critical.vexaemulator.MainActivity
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

/** Keeps the process and its network alive while SteamLibrary downloads in the background. */
class SteamTransferService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private var watch: Job? = null
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel("steam-downloads", "Steam downloads", NotificationManager.IMPORTANCE_LOW))
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        startForeground(32, Notification.Builder(this, "steam-downloads")
            .setSmallIcon(android.R.drawable.stat_sys_download).setContentTitle("Steam download")
            .setContentText("Downloading or checking game files.")
            .setContentIntent(open).setOngoing(true).setProgress(0, 0, true).build())
        watch?.cancel()
        watch = scope.launch {
            SteamLibrary.state.first { it.downloads.isEmpty() }
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf(startId)
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        fun start(context: Context) {
            // Android refuses this from the background. The download itself still runs then.
            runCatching { context.startForegroundService(Intent(context, SteamTransferService::class.java)) }
                .onFailure { Log.w("VexaSteamLibrary", "Download service not started: ${it.javaClass.simpleName}") }
        }
    }
}
