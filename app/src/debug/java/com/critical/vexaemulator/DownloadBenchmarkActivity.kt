package com.critical.vexaemulator
import android.app.Activity
import android.os.Bundle
import android.widget.TextView
import com.critical.vexaemulator.steam.SteamLink
import com.critical.vexaemulator.steam.library.SteamDepotDownloader
import `in`.dragonbra.javasteam.steam.handlers.steamapps.SteamApps
import `in`.dragonbra.javasteam.steam.handlers.steamapps.PICSRequest
import kotlinx.coroutines.*
import kotlinx.coroutines.future.await
import java.io.File
class DownloadBenchmarkActivity : Activity() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val view = TextView(this).apply { text = "Steam download benchmark..."; textSize = 14f }
        setContentView(view)
        val output = File(filesDir, "artifacts/download-benchmark.txt").apply { parentFile?.mkdirs(); writeText("") }
        fun report(line: String) { output.appendText(line + "\n"); android.util.Log.i("VexaDownloadBench", line); runOnUiThread { view.append("\n" + line) } }
        scope.launch {
            try {
                withTimeout(60000) { SteamLink.ensureOnline(applicationContext) }
                val client = SteamLink.connectedClient() ?: error("Steam offline")
                val id = intent.getIntExtra("appId", 588650)
                val result = withTimeout(45000) { client.getHandler(SteamApps::class.java)!!.picsGetProductInfo(listOf(PICSRequest(id)), emptyList(), false).toFuture().await() }
                val info = result.results.flatMap { it.apps.values }.first { it.id == id }.keyValues
                SteamDepotDownloader.benchmark(client, info, id, ::report)
                report("COMPLETE")
            } catch (e: Exception) { report("FAILED " + e.javaClass.simpleName) }
        }
    }
    override fun onDestroy() { scope.cancel(); super.onDestroy() }
}
