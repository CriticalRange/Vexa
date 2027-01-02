package com.critical.vexaemulator.steam

import com.critical.vexaemulator.guest.GuestProgram
import com.critical.vexaemulator.x11.ProtonLaunch
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

class SteamClientHostTest {
    private fun program(vararg sections: String): File {
        val bytes = ByteBuffer.allocate(0x80 + 24 + 224 + sections.size * 40).order(ByteOrder.LITTLE_ENDIAN)
        bytes.put(0, 0x4d).put(1, 0x5a).putInt(60, 0x80)
        bytes.putInt(0x80, 0x4550).putShort(0x84, 0x14c).putShort(0x86, sections.size.toShort())
        bytes.putShort(0x80 + 20, 224).putShort(0x80 + 22, 0x102).putShort(0x80 + 24, 0x10b).putInt(0x80 + 24 + 92, 16)
        sections.forEachIndexed { index, name ->
            name.toByteArray().forEachIndexed { at, byte -> bytes.put(0x80 + 24 + 224 + index * 40 + at, byte) }
        }
        return File.createTempFile("game", ".exe").apply { deleteOnExit(); writeBytes(bytes.array()) }
    }

    @Test
    fun `only a game with Steam's protection starts the client`() {
        val shielded = program(".text", ".rsrc", ".bind")
        val plain = program(".text", ".rsrc")
        assertTrue(SteamClientHost.isNeeded(shielded, emptyList()))
        assertFalse(SteamClientHost.isNeeded(plain, emptyList()))
        assertFalse(SteamClientHost.isNeeded(shielded, listOf("VEXA_STEAM_CLIENT=0")))
        assertTrue(SteamClientHost.isNeeded(plain, listOf("VEXA_STEAM_CLIENT=1")))
    }

    @Test
    fun `Steam games run with the client unless it is switched off`() {
        fun game(vararg env: String, appId: String? = null) = GuestProgram(
            id = "g", title = "g", summary = "", assetPath = "", fileName = "g.exe", env = env.toList(), steamAppId = appId,
        )
        val on = listOf("VEXA_STEAM_CLIENT=1")
        val off = listOf("VEXA_STEAM_CLIENT=0")
        assertEquals(on, SteamClientHost.choice(game(appId = "960090"), null))
        assertEquals(on, SteamClientHost.choice(game("SteamAppId=960090"), null))
        assertEquals(off, SteamClientHost.choice(game(appId = "960090"), false))
        assertEquals(on, SteamClientHost.choice(game(), true))
        assertEquals(emptyList<String>(), SteamClientHost.choice(game(), null))
        assertEquals(emptyList<String>(), SteamClientHost.choice(game("SteamAppId=0"), null))
        assertEquals(emptyList<String>(), SteamClientHost.choice(game("VEXA_EPIC_APP=x"), true))
    }

    @Test
    fun `only 32-bit Windows games get the fast x87, and a given choice stays`() {
        val game = program(".text")
        assertEquals(listOf("A=1", "FEX_X87REDUCEDPRECISION=1"), ProtonLaunch.fastX87(listOf("A=1"), game))
        assertEquals(listOf("FEX_X87REDUCEDPRECISION=0"), ProtonLaunch.fastX87(listOf("FEX_X87REDUCEDPRECISION=0"), game))
        val other = File.createTempFile("game", ".bin").apply { deleteOnExit(); writeText("no program") }
        assertEquals(emptyList<String>(), ProtonLaunch.fastX87(emptyList(), other))
    }

    @Test
    fun `the game keeps its environment and learns where the client is`() {
        val result = SteamClientHost.gameEnvironment(listOf("A=1", "WINE_ANDROID_STEAMCLIENT=/old"), "/s", "/c")
        assertEquals(
            listOf(
                "A=1", "VEXA_STEAM_IPC=/s", "STEAM_COMPAT_CLIENT_INSTALL_PATH=/c",
                "WINE_ANDROID_STEAMCLIENT=/c/androidarm64/libsteamclient.so",
            ),
            result,
        )
        assertTrue(SteamClientHost.isUsedBy(result))
        assertEquals(result.toSet(), SteamClientHost.gameEnvironment(result, "/s", "/c").toSet())
    }

    @Test
    fun `the last finished sign-in of the log counts`() {
        val line = "[2027-01-01 20:53:01] [Logged On, 4, 0] [U:1:%s] RecvMsgClientLogOnResponse() : processing complete\n"
        assertEquals(42L, SteamClientHost.account(line.format("7") + line.format("42")))
        assertNull(SteamClientHost.account("[2027-01-01 20:53:01] [Logging On, 4, 0] [U:1:7] RecvMsgClientLogOnResponse() : 'OK'\n"))
    }
}
