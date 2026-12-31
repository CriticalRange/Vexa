package com.critical.vexaemulator.epic

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.os.IBinder
import com.critical.vexaemulator.EpicActivity
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import org.json.JSONObject

/** Downloads continue when the library activity is backgrounded; stop keeps resume data. */
class EpicTransferService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private var transfer: Job? = null
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == "cancel") {
            transfer?.cancel()
            LegendaryBackend.cancel()
            if (transfer?.isActive != true) stopSelf()
            return START_NOT_STICKY
        }
        val manager = getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel("epic-downloads", "Epic downloads", NotificationManager.IMPORTANCE_LOW))
        val open = PendingIntent.getActivity(this, 0, Intent(this, EpicActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        val cancel = PendingIntent.getService(this, 1, Intent(this, EpicTransferService::class.java).setAction("cancel"), PendingIntent.FLAG_IMMUTABLE)
        startForeground(31, Notification.Builder(this, "epic-downloads")
            .setSmallIcon(android.R.drawable.stat_sys_download).setContentTitle("Epic Games download")
            .setContentText("Downloading or checking files. Stop to pause; retry to resume.")
            .setContentIntent(open).setOngoing(true).addAction(Notification.Action.Builder(null, "Stop", cancel).build())
            .setProgress(0, 0, true).build())
        if (transfer?.isActive == true) return START_NOT_STICKY
        val app = intent?.getStringExtra("appName")
        if (app.isNullOrBlank()) {
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
            return START_NOT_STICKY
        }
        transfer = scope.launch {
            try {
                EpicLibrary.operation(applicationContext, if (intent.getBooleanExtra("repair", false)) "repair" else "install",
                    JSONObject().put("appName", app))
            } finally {
                stopForeground(STOP_FOREGROUND_REMOVE)
                stopSelf()
            }
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        transfer?.cancel()
        LegendaryBackend.cancel()
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        fun start(context: Context, app: String, repair: Boolean = false) {
            context.startForegroundService(Intent(context, EpicTransferService::class.java)
                .putExtra("appName", app).putExtra("repair", repair))
        }
        fun stop(context: Context) {
            context.startService(Intent(context, EpicTransferService::class.java).setAction("cancel"))
        }
    }
}
