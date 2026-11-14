package com.critical.vexaemulator.steam
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Test
class AndroidSteamConnectionTest {
    @Test fun disconnectSignalsExactlyOnce() {
        val connection = AndroidSteamConnection(OkHttpClient())
        val notices = mutableListOf<Boolean>()
        connection.getDisconnected().addEventHandler { _, event -> notices.add(event.isUserInitiated) }
        connection.disconnect(true)
        connection.disconnect(true)
        assertEquals(listOf(true), notices)
    }
    @Test fun sendWithoutOpenSocketSignalsFailureAndDoesNotPretendUserCancelled() {
        val connection = AndroidSteamConnection(OkHttpClient())
        val notices = mutableListOf<Boolean>()
        connection.getDisconnected().addEventHandler { _, event -> notices.add(event.isUserInitiated) }
        connection.send(byteArrayOf(1))
        connection.disconnect(true)
        assertEquals(listOf(false), notices)
    }
}
