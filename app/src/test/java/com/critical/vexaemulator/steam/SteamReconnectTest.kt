package com.critical.vexaemulator.steam

import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.steam.authentication.AuthenticationException
import `in`.dragonbra.javasteam.steam.steamclient.AsyncJobFailedException
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test
import java.util.concurrent.CompletionException

class SteamReconnectTest {
    @Test fun droppedConnectionIsReopenedAndTheSameRequestContinues() = runBlocking {
        val reconnects = mutableListOf<Int>()
        var asked = 0
        val answer = retryOverDrops(1, { true }, {
            reconnects += it
            if (it == 1) throw SteamConnectionLost("network still blocked")
        }) {
            if (asked++ == 0) throw CompletionException(AsyncJobFailedException())
            "approved"
        }
        assertEquals("approved", answer)
        assertEquals(listOf(1, 2), reconnects)
        assertEquals(2, asked)
    }

    @Test fun steamSayingNoIsNotRetried() {
        var asked = 0
        assertThrows(AuthenticationException::class.java) {
            runBlocking {
                retryOverDrops<Unit>(1, { true }, {}) {
                    asked++
                    throw AuthenticationException("no", EResult.Expired)
                }
            }
        }
        assertEquals(1, asked)
    }

    @Test fun cancelledSignInStopsRetrying() {
        var asked = 0
        assertThrows(AsyncJobFailedException::class.java) {
            runBlocking {
                retryOverDrops<Unit>(1, { false }, {}) { asked++; throw AsyncJobFailedException() }
            }
        }
        assertEquals(1, asked)
    }

    @Test fun downloadResumesAfterNetworkSwitch() = runBlocking {
        var fetched = 0L
        var runs = 0
        var notices = 0
        // Cancelling a Steam job surfaces as a cancellation although nobody cancelled the download.
        val done = resumeDownload({ fetched }, { notices++ }, maxIdle = 1, pauseMs = { 1 }) {
            fetched += 10
            if (++runs < 4) throw java.util.concurrent.CancellationException()
            "installed"
        }
        assertEquals("installed", done)
        assertEquals(3, notices)
    }

    @Test fun downloadGivesUpWithoutProgressAndNeverRetriesAFullDisk() {
        var runs = 0
        assertThrows(SteamConnectionLost::class.java) {
            runBlocking {
                resumeDownload<Unit>({ 0 }, {}, maxIdle = 2, pauseMs = { 1 }) { runs++; throw SteamConnectionLost("offline") }
            }
        }
        assertEquals(3, runs)
        runs = 0
        assertThrows(java.io.IOException::class.java) {
            runBlocking {
                resumeDownload<Unit>({ 0 }, {}, pauseMs = { 1 }) { runs++; throw java.io.IOException("write failed: ENOSPC") }
            }
        }
        assertEquals(1, runs)
    }

    @Test fun overallTimeLimitStillEndsIt() {
        assertThrows(TimeoutCancellationException::class.java) {
            runBlocking {
                withTimeout(60) { retryOverDrops<Unit>(5, { true }, {}) { throw AsyncJobFailedException() } }
            }
        }
    }
}
