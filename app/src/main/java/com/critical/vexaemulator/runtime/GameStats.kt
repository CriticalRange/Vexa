package com.critical.vexaemulator.runtime

import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.os.Process
import android.os.SystemClock
import android.system.Os
import android.system.OsConstants
import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteOrder
import java.nio.MappedByteBuffer
import java.nio.channels.FileChannel

/** Reads what the statistics over the game show. Not thread safe; [read] is meant to be called about once a second. */
class GameStats(private val context: Context, private val framesFile: () -> File?) {
    /** [fps] and [slowestMs] are null while the game shows no frames. */
    data class Reading(val fps: Int?, val slowestMs: Int?, val cpuPercent: Int, val batteryCelsius: Int?)

    private var page: MappedByteBuffer? = null
    private var frames = 0
    private var at = 0L
    private var ticks = emptyMap<Int, Long>()

    /** Null for the first call, which only sets the starting point. */
    fun read(): Reading? {
        val now = SystemClock.elapsedRealtimeNanos()
        val seconds = (now - at) / 1e9
        val first = at == 0L
        at = now
        val shown = framesShown()
        val slowest = page?.getInt(4) ?: 0
        page?.putInt(4, 0)
        val before = ticks
        ticks = cpuTicks()
        if (first) return null
        val used = ticks.entries.sumOf { (pid, value) -> (value - (before[pid] ?: value)).coerceAtLeast(0) }
        val cpu = used * 100.0 / TICKS_PER_SECOND / Runtime.getRuntime().availableProcessors() / seconds
        return Reading(
            fps = if (shown > 0) Math.round(shown / seconds).toInt() else null,
            slowestMs = if (shown > 0 && slowest > 0) Math.round(slowest / 1000f) else null,
            cpuPercent = Math.round(cpu).toInt().coerceIn(0, 100),
            batteryCelsius = context.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
                ?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0)?.takeIf { it > 0 }?.let { Math.round(it / 10f) },
        )
    }

    private fun framesShown(): Int {
        val before = frames
        page?.let { frames = it.getInt(0) }
        if (page != null && frames != before) return frames - before
        // No new frame: the file may have been made again for a new launch.
        page = runCatching {
            val file = framesFile()?.takeIf { it.length() >= SIZE } ?: return@runCatching null
            RandomAccessFile(file, "rw").use { it.channel.map(FileChannel.MapMode.READ_WRITE, 0, SIZE) }
                .apply { order(ByteOrder.nativeOrder()) }
        }.getOrNull()
        frames = page?.getInt(0) ?: 0
        return 0
    }

    /** Processor time of each of VEXA's processes, the game's included. Android hides the others. */
    private fun cpuTicks(): Map<Int, Long> = File("/proc").list().orEmpty().mapNotNull { it.toIntOrNull() }.mapNotNull { pid ->
        runCatching {
            if (Os.stat("/proc/$pid").st_uid != Process.myUid()) return@mapNotNull null
            pid to ticksOf(File("/proc/$pid/stat").readText())
        }.getOrNull()
    }.toMap()

    companion object {
        private const val SIZE = 8L
        private val TICKS_PER_SECOND by lazy { Os.sysconf(OsConstants._SC_CLK_TCK).coerceAtLeast(1) }

        /** User and system time in a /proc/pid/stat line. The name in parentheses may hold spaces. */
        internal fun ticksOf(stat: String): Long {
            val fields = stat.substringAfterLast(')').trim().split(' ')
            return fields[11].toLong() + fields[12].toLong()
        }
    }
}
