package com.critical.vexaemulator.steam

import org.junit.Assert.assertEquals
import org.junit.Test
import java.io.ByteArrayInputStream
import java.io.DataInputStream

class SteamClientLoginTest {
    private fun read(vararg bytes: ByteArray) =
        SteamClientLogin.readMessage(DataInputStream(ByteArrayInputStream(bytes.reduce { a, b -> a + b })))

    @Test fun framesSurviveTheRoundTripAtEveryLengthForm() {
        for (size in listOf(1, 125, 126, 5000)) {
            val text = "a".repeat(size)
            val sent = SteamClientLogin.frame(text.toByteArray(), byteArrayOf(0, 0, 0, 0))
            val head = if (size < 126) 2 else 4
            assertEquals(text, read(sent.copyOfRange(0, head), sent.copyOfRange(head + 4, sent.size)))
        }
    }

    @Test fun joinsPartsAndSkipsPings() =
        assertEquals("abcd", read(byteArrayOf(1, 2, 97, 98), byteArrayOf(0x89.toByte(), 1, 0), byteArrayOf(0x80.toByte(), 2, 99, 100)))
}
