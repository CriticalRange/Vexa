package com.critical.vexaemulator.steam

import `in`.dragonbra.javasteam.steam.steamclient.AsyncJobFailedException
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import java.io.IOException
import java.net.SocketException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.util.concurrent.CancellationException
import java.util.concurrent.CompletionException
import java.util.concurrent.ExecutionException
import javax.net.ssl.SSLException

/** The socket went away. The sign-in itself is still valid on Steam's side. */
internal class SteamConnectionLost(message: String) : IllegalStateException(message)

/**
 * True when Steam never answered, as opposed to answering "no".
 * A job that times out is reported as a cancellation, so callers must first
 * check that their own coroutine is still active.
 */
internal fun isConnectionLoss(error: Throwable): Boolean {
    val real = rootFailure(error)
    return real is AsyncJobFailedException || real is SteamConnectionLost ||
        real is IOException || real is CancellationException
}

private fun rootFailure(error: Throwable): Throwable {
    var real = error
    while ((real is ExecutionException || real is CompletionException) && real.cause != null) real = real.cause!!
    return real
}

/** Like [isConnectionLoss], but a full disk is also an IOException and must not be retried. */
internal fun isDownloadInterruption(error: Throwable): Boolean {
    val real = rootFailure(error)
    if (real is IOException) {
        return real is SocketException || real is SocketTimeoutException ||
            real is UnknownHostException || real is SSLException
    }
    return isConnectionLoss(real)
}

/**
 * Repeats a download [attempt] until it finishes. Each attempt reuses the chunks already on
 * disk. Gives up after [maxIdle] attempts in a row that fetched nothing new.
 */
internal suspend fun <T> resumeDownload(
    fetchedBytes: () -> Long,
    onInterrupted: () -> Unit,
    maxIdle: Int = 30,
    pauseMs: (idle: Int) -> Long = { (it * 2_000L).coerceAtMost(30_000L) },
    attempt: suspend () -> T,
): T {
    var idle = 0
    while (true) {
        val before = fetchedBytes()
        try {
            return attempt()
        } catch (error: Throwable) {
            currentCoroutineContext().ensureActive()
            if (!isDownloadInterruption(error)) throw error
            idle = if (fetchedBytes() > before) 1 else idle + 1
            if (idle > maxIdle) throw error
            onInterrupted()
            delay(pauseMs(idle))
        }
    }
}

/**
 * Runs [request], reconnecting and asking again whenever the connection is lost.
 * Android cuts the app's sockets while the user is in the Steam app approving the
 * sign-in, so a lost connection there is the normal case. The caller bounds the time.
 */
internal suspend fun <T> retryOverDrops(
    pauseMs: Long,
    stillWanted: () -> Boolean,
    reconnect: suspend (attempt: Int) -> Unit,
    request: suspend () -> T,
): T {
    var attempt = 0
    while (true) {
        try {
            if (attempt > 0) reconnect(attempt)
            return request()
        } catch (error: Throwable) {
            currentCoroutineContext().ensureActive()
            if (!stillWanted() || !isConnectionLoss(error)) throw error
            attempt++
            delay(pauseMs)
        }
    }
}
