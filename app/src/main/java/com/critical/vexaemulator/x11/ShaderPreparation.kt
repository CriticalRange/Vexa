package com.critical.vexaemulator.x11

import android.content.Context
import android.system.Os
import java.io.File
import java.io.RandomAccessFile
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import org.json.JSONObject

/** Native ARM64 replay builds the driver cache consumed by the capture layer. */
object ShaderPreparation {
    private val message = MutableStateFlow<String?>(null)
    val progress = message.asStateFlow()
    private val preparing = MutableStateFlow(false)
    val isPreparing = preparing.asStateFlow()
    @Volatile private var active: Process? = null
    fun cancel() { active?.destroyForcibly() }

    internal fun counts(log: String, played: Boolean): Map<String, Int> {
        val pattern = if (played) Regex("Playing back (\\d+) (graphics|compute|raytracing) pipelines")
            else Regex("(?m)^.*?\\b(graphics|compute|raytracing) pipelines:\\s+(\\d+)\\s*$")
        return pattern.findAll(log).associate {
            if (played) it.groupValues[2] to it.groupValues[1].toInt()
            else it.groupValues[1] to it.groupValues[2].toInt()
        }
    }

    internal fun isComplete(log: String, exit: Int): Boolean {
        val expected = counts(log, false)
        val compiled = counts(log, true)
        return exit == 0 && !log.contains("Fossilize ERROR:") && !log.contains("skipping.") &&
            expected.isNotEmpty() && expected.all { (kind, count) -> compiled[kind] == count }
    }

    fun prepare(context: Context, appId: String): List<String> {
        message.value = null
        require(appId.matches(Regex("[0-9]{1,20}")) && appId.any { it != '0' }) {
            "Shader preparation needs a nonzero SteamAppId"
        }
        val root = File(context.filesDir, "shadercache/$appId/v1").apply { mkdirs() }
        val databases = root.listFiles().orEmpty().filter { it.isFile && it.extension == "foz" && it.name != "combined.tmp.foz" }.sortedBy { it.name }
        val tool = File(context.applicationInfo.nativeLibraryDir, "libvexashaderreplay.so")
        val started = System.currentTimeMillis()
        val cache = File(root, "driver.bin")
        val working = File(root, "preparing.bin")
        val logFile = File(root, "preload.log")
        val combined = File(root, "combined.tmp.foz")
        val snapshots = databases.associateWith { it.length() to it.lastModified() }
        val status = JSONObject().put("databases", databases.size).put("started", started)
        preparing.value = true
        message.value = "Checking shader cache"
        try {
            RandomAccessFile(File(root, "preparation.lock"), "rw").channel.use { channel ->
                val lock = channel.tryLock()
                if (lock == null) {
                    status.put("state", "busy")
                } else lock.use {
                    if (databases.isEmpty()) {
                        status.put("state", "first-run-recording")
                        message.value = "İlk çalıştırma: shader kaydı oyun sırasında oluşturulacak"
                    } else if (!tool.isFile) {
                        status.put("state", "tool-missing")
                        message.value = "Shader hazırlama aracı bulunamadı"
                    } else {
                        // A crashed/cancelled replay never overwrites the last valid cache.
                        working.delete()
                        if (cache.isFile) cache.copyTo(working, overwrite = true)
                        var inputs = databases
                        val mergeTool = File(context.applicationInfo.nativeLibraryDir, "libvexashadermerge.so")
                        if (databases.isNotEmpty() && mergeTool.isFile) {
                            combined.delete()
                            message.value = "Shader kayıtları birleştiriliyor"
                            val merge = ProcessBuilder(listOf(mergeTool.path, combined.path) + databases.map { it.path })
                                .redirectErrorStream(true).redirectOutput(File(root, "merge.log")).start()
                            active = merge
                            if (merge.waitFor(5, TimeUnit.MINUTES)) {
                                status.put("mergeExit", merge.exitValue())
                                if (merge.exitValue() == 0 && combined.length() > 0) inputs = listOf(combined)
                            } else {
                                merge.destroyForcibly().waitFor()
                                status.put("mergeTimeout", true)
                            }
                        }
                        val command = listOf(tool.path, "--num-threads", "2", "--on-disk-pipeline-cache",
                            working.path) + inputs.map { it.path }
                        val builder = ProcessBuilder(command).redirectErrorStream(true).redirectOutput(logFile)
                        builder.environment().keys.removeAll { it.startsWith("FOSSILIZE_") || it.startsWith("VEXA_SHADER_") }
                        val process = builder.start()
                        active = process
                        var finished = false
                        // Budget allows large real databases; no artificial delay or fake percentage.
                        while (System.currentTimeMillis() - started < TimeUnit.MINUTES.toMillis(30)) {
                            message.value = "Shader'lar hazırlanıyor · ${(System.currentTimeMillis() - started) / 1000} sn"
                            if (process.waitFor(250, TimeUnit.MILLISECONDS)) { finished = true; break }
                        }
                        if (!finished) process.destroyForcibly().waitFor()
                        val log = logFile.readText()
                        val expected = counts(log, false)
                        val compiled = counts(log, true)
                        val errors = log.lineSequence().count { it.contains("Fossilize ERROR:") }
                        val skipped = log.lineSequence().count { it.contains("skipping.") }
                        val complete = finished && isComplete(log, process.exitValue())
                        status.put("exit", process.exitValue()).put("timeout", !finished)
                            .put("expected", JSONObject(expected)).put("compiled", JSONObject(compiled))
                            .put("errors", errors).put("skipped", skipped)
                            .put("state", if (complete) "complete" else "incomplete")
                        if (finished && process.exitValue() == 0 && errors == 0 && working.length() >= 32) {
                            Os.rename(working.path, cache.path)
                        }
                        if (complete && inputs == listOf(combined)) {
                            val consolidated = File(root, "pipelines.foz")
                            Os.rename(combined.path, consolidated.path)
                            for (file in databases) {
                                if (file != consolidated && file.parentFile == root &&
                                    snapshots[file] == (file.length() to file.lastModified())) file.delete()
                            }
                            status.put("consolidated", true)
                        }
                        val count = compiled.values.sum()
                        message.value = if (complete) "$count pipeline hazır" else
                            "Shader hazırlığı tamamlanamadı · $count pipeline hazır"
                    }
                }
            }
        } catch (error: Exception) {
            active?.destroyForcibly()
            status.put("state", "failed").put("error", error.toString())
            message.value = "Shader hazırlığı başarısız; oyun başlatılıyor"
        } finally {
            active = null
            preparing.value = false
            status.put("milliseconds", System.currentTimeMillis() - started).put("cacheBytes", cache.length())
            runCatching {
                val report = File(root, "preload.json.tmp")
                report.writeText(status.toString(2))
                Os.rename(report.path, File(root, "preload.json").path)
            }
        }
        return listOf("VEXA_SHADER_CACHE_DIR=${root.path}",
            "FOSSILIZE_DUMP_PATH=${File(root, "pipelines").path}",
            "FOSSILIZE_DUMP_SIGSEGV=0",
            "FOSSILIZE_DUMP_PATH_READ_ONLY=${File(root, "pipelines.foz").path}",
            "VEXA_SHADER_LAYER_PATH=${context.applicationInfo.nativeLibraryDir}")
    }
}
