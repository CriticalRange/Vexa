package com.critical.vexaemulator.guest

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

class WindowsGraphicsTest {
    @get:Rule
    val folder = TemporaryFolder()
    private var build = "ours"

    private fun install(proton: File) = WindowsGraphics.install(
        proton, { if (it == "x86_64") listOf("d3d11.dll", "README") else emptyList() }, { "$build $it".toByteArray() },
    )

    @Test
    fun originalsAreKeptAcrossUpdates() {
        val proton = folder.newFolder("proton")
        val dll = File(proton, "files/lib/wine/dxvk/x86_64-windows/d3d11.dll").apply { parentFile!!.mkdirs(); writeText("stock") }
        val other = File(dll.parentFile, "d3d9.dll").apply { writeText("stock 9") }
        val original = File(proton, "files/lib/wine/dxvk-original/x86_64-windows/d3d11.dll")

        assertEquals(1, install(proton))
        assertEquals("ours x86_64/d3d11.dll", dll.readText())
        assertEquals("stock", original.readText())
        assertEquals("stock 9", other.readText())
        assertEquals("nothing to do", 0, install(proton))

        build = "newer"
        assertEquals(1, install(proton))
        assertEquals("newer x86_64/d3d11.dll", dll.readText())
        assertEquals("stock", original.readText())
    }

    @Test
    fun aProtonWithoutDxvkIsLeftAlone() {
        val proton = folder.newFolder("proton")
        assertEquals(0, install(proton))
        assertEquals(0, proton.list()!!.size)
    }

    @Test
    fun theGameFolderGetsItsOwnFilesBack() {
        val game = folder.newFolder("game")
        val backup = folder.newFolder("backup")
        File(game, "d3d11.dll").writeText("ours")
        File(game, "dxgi.dll").writeText("ours")
        File(backup, "d3d11.dll").writeText("the game's")
        WindowsGraphics.restoreGameFolder(game, backup)
        assertEquals("without our marker nothing is touched", "ours", File(game, "d3d11.dll").readText())

        File(game, ".vexa-dxvk.json").writeText("{}")
        WindowsGraphics.restoreGameFolder(game, backup)
        assertEquals("the game's", File(game, "d3d11.dll").readText())
        assertFalse(File(game, "dxgi.dll").exists())
        assertFalse(File(game, ".vexa-dxvk.json").exists())
    }
}
