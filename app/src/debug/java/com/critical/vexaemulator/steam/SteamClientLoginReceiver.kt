package com.critical.vexaemulator.steam

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.util.Log
import kotlin.concurrent.thread

// Debug builds only, and only adb holds the permission the manifest asks for:
// adb shell am broadcast -n com.critical.vexaemulator/.steam.SteamClientLoginReceiver
class SteamClientLoginReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val pending = goAsync()
        thread {
            val line = try {
                SteamClientLogin.signIn(context.applicationContext)?.let { "result=$it" } ?: "no saved session"
            } catch (error: Exception) {
                "failed: ${error.javaClass.simpleName}" + if (error is java.io.IOException) " ${error.message}" else ""
            }
            Log.i("VexaSteamClient", "Sign-in handover $line")
            pending.finish()
        }
    }
}
