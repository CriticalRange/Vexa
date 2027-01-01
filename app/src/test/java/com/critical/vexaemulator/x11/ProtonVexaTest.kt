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

    private fun environment(vararg overrides: String, graphics: List<String> = listOf("d3d11.dll", "dxgi.dll")) =
        ProtonVexa.environment(
            root = "/r", native = "/n", appId = "7", home = "/h", prefix = "/p", socket = "/s", version = "1",
            graphics = graphics, padFile = "/pad", vsyncFile = "/vsync", refreshRate = 120f, overrides = overrides.toList(),
        ).also { list ->
            val keys = list.map { it.substringBefore('=') }
            assertEquals("each variable once", keys.toSet().size, keys.size)
        }

    @Test
    fun aLaunchCannotReplaceTheRuntimesOwnPaths() {
        val result = environment("WINEPREFIX=/elsewhere", "LD_PRELOAD=/other.so", "VEXA_PROTON_RUNTIME=arm64", "GAME=1")
        assertTrue("WINEPREFIX=/p" in result)
        assertTrue("LD_PRELOAD=/n/libvexaexec.so" in result)
        assertTrue("GAME=1" in result)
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

    @Test
    fun savesAreCopiedOnceAndTheSourceIsUntouched() {
        val source = folder.newFolder("x86")
        val target = File(folder.root, "arm64")
        val save = File(source, "drive_c/users/steamuser/Saved Games/Game/slot1").apply { parentFile!!.mkdirs(); writeText("old") }
        File(source, "drive_c/users/steamuser/Temp/junk").apply { parentFile!!.mkdirs(); writeText("x") }
        File(source, "drive_c/windows/system.ini").apply { parentFile!!.mkdirs(); writeText("x") }

        assertEquals(1, ProtonVexa.seedSaves(source, target))
        val copy = File(target, "drive_c/users/steamuser/Saved Games/Game/slot1")
        assertEquals("old", copy.readText())
        assertFalse(File(target, "drive_c/windows").exists())

        copy.writeText("played on")
        save.writeText("played on elsewhere")
        assertEquals(0, ProtonVexa.seedSaves(source, target))
        assertEquals("played on", copy.readText())
        assertEquals("played on elsewhere", save.readText())
    }

    @Test
    fun aNewerSaveInTheTargetIsKept() {
        val source = folder.newFolder("x86")
        val target = folder.newFolder("arm64")
        for ((root, text) in listOf(source to "old", target to "mine"))
            File(root, "drive_c/users/u/save").apply { parentFile!!.mkdirs(); writeText(text) }
        assertEquals(0, ProtonVexa.seedSaves(source, target))
        assertEquals("mine", File(target, "drive_c/users/u/save").readText())
    }

    @Test
    fun aGameWithoutAnOldPrefixStartsEmpty() {
        val target = File(folder.root, "arm64")
        assertEquals(0, ProtonVexa.seedSaves(File(folder.root, "missing"), target))
        assertTrue(Files.isDirectory(target.toPath()))
    }
}
