package com.critical.vexaemulator.ui

import com.critical.vexaemulator.guest.GuestProgram
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import java.io.File

class ProgramPlatformTest {
    @Test fun `catalog programs are linux`() {
        assertEquals("Linux", game("celeste").platformName())
    }

    @Test fun `stored steam system is shown`() {
        val windows = game("steam-1").copy(system = "windows", userAdded = true)
        val linux = game("steam-2").copy(system = "linux", userAdded = true)
        assertEquals("Windows", windows.platformName())
        assertEquals("Linux", linux.platformName())
    }

    @Test fun `an installed file header beats a missing record`() {
        val program = game("added").copy(userAdded = true, fileName = "game.exe")
        val elf = File.createTempFile("guest", ".bin")
        elf.writeBytes(byteArrayOf(0x7f, 0x45, 0x4c, 0x46))
        assertEquals("Linux", program.platformName(elf))
        val unknown = File.createTempFile("guest", ".bin")
        unknown.writeBytes(byteArrayOf(0x4d, 0x5a))
        assertNull(program.platformName(unknown))
        elf.delete()
        unknown.delete()
    }

    @Test fun `an uninstalled steam page does not guess`() {
        val pending = game("steam-9").copy(fileName = "")
        assertNull(pending.platformName())
    }

    private fun game(id: String) =
        GuestProgram(
            id = id,
            title = id,
            summary = "",
            assetPath = "guests/$id",
            fileName = id,
            preinstalled = true,
        )
}
