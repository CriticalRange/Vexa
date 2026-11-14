package com.critical.vexaemulator.steam

import com.critical.vexaemulator.steam.library.DepotProgress
import com.critical.vexaemulator.steam.library.DownloadControl
import com.critical.vexaemulator.steam.library.DownloadProgressTracker
import com.critical.vexaemulator.steam.library.SteamDepotDownloader
import kotlinx.coroutines.async
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.*
import org.junit.Test

class SteamDownloadProgressTest {
    @Test fun pauseBlocksAndResumeReleasesWork() = runBlocking {
        val control = DownloadControl()
        assertTrue(control.toggle())
        val job = async { control.awaitRunning(); true }
        delay(30)
        assertFalse(job.isCompleted)
        assertFalse(control.toggle())
        assertTrue(withTimeout(1000) { job.await() })
    }

    @Test fun pausedWorkCanBeCancelled() = runBlocking {
        val control = DownloadControl()
        control.toggle()
        val job = async { control.awaitRunning() }
        delay(30)
        withTimeout(1000) { job.cancelAndJoin() }
        assertTrue(job.isCancelled)
    }

    @Test fun reusedBytesNeverCountAsNetworkSpeed() {
        var latest: DepotProgress? = null
        val tracker = DownloadProgressTracker(1000) { latest = it }
        tracker.addCompleted(600)
        tracker.publish(false)
        assertEquals(600L, latest!!.receivedBytes)
        assertEquals(0L, latest!!.bytesPerSecond)
        tracker.publish(true)
        assertTrue(latest!!.paused)
        assertEquals(0L, latest!!.bytesPerSecond)
    }

    @Test fun chunkChecksumRejectsSameLengthCorruption() {
        val expected = byteArrayOf(1, 2, 3, 4)
        val checksum = `in`.dragonbra.javasteam.util.Adler32.calculate(expected)
        assertTrue(SteamDepotDownloader.chunkMatches(expected, checksum))
        assertFalse(SteamDepotDownloader.chunkMatches(byteArrayOf(1, 2, 0, 4), checksum))
    }
}
