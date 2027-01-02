package com.critical.vexaemulator.x11

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.nio.file.Files

class ProtonVexaTest {
    @get:Rule
    val folder = TemporaryFolder()

    private fun environment(
        vararg overrides: String, graphics: List<String> = listOf("d3d11.dll", "dxgi.dll"), appId: String = "7",
    ) =
        ProtonVexa.environment(
            root = "/r", native = "/n", glHost = "/gl", appId = appId, home = "/h", prefix = "/p", socket = "/s", version = "1",
            graphics = graphics, padFile = "/pad", vsyncFile = "/vsync", refreshRate = 120f, overrides = overrides.toList(),
        ).also { list ->
            val keys = list.map { it.substringBefore('=') }
            assertEquals("each variable once", keys.toSet().size, keys.size)
        }

    @Test
    fun aLaunchCannotReplaceTheRuntimesOwnPaths() {
        val result = environment("WINEPREFIX=/elsewhere", "LD_PRELOAD=/other.so", "VEXA_X11_SOCKET=/arm64", "GAME=1")
        assertTrue("WINEPREFIX=/p" in result)
        assertTrue("LD_PRELOAD=/n/libvexaexec.so" in result)
        assertTrue("GAME=1" in result)
    }

    @Test
    fun anEpicGameHasNoSteamIdentityAndWritesNoCommandLines() {
        val key = com.critical.vexaemulator.epic.EpicIdentity.key("abc")
        val result = environment("SteamAppId=123", "VEXA_EPIC_APP=abc", appId = key)
        assertTrue("SteamAppId=0" in result)
        assertTrue("SteamGameId=0" in result)
        assertTrue("WINEDEBUG=-all" in result)
        assertTrue("SteamAppId=7" in environment())
        assertFalse("WINEDEBUG=-all" in environment())
    }

    @Test
    fun aLaunchCanReplaceDefaults() {
        val result = environment("WINEDEBUG=+seh")
        assertTrue("WINEDEBUG=+seh" in result)
    }

    @Test
    fun dllOverridesOfTheLaunchComeBeforeDxvk() {
        assertTrue("WINEDLLOVERRIDES=d3d11,dxgi=n,b" in environment())
        assertTrue("WINEDLLOVERRIDES=dinput8=n;d3d11,dxgi=n,b" in environment("WINEDLLOVERRIDES=dinput8=n"))
        assertFalse(environment(graphics = emptyList()).any { it.startsWith("WINEDLLOVERRIDES=") })
    }
}
