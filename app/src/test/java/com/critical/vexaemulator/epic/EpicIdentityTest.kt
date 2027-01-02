package com.critical.vexaemulator.epic

import com.critical.vexaemulator.guest.GuestProgram
import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.net.Socket
import java.nio.file.Files

class EpicIdentityTest {
    @Test fun identityMatchesBackendAndCannotEscapePaths() {
        assertEquals("epic-ba7816bf8f01cfea414140de5dae2223", EpicIdentity.key("abc"))
        assertTrue(EpicIdentity.validCacheKey(EpicIdentity.key("../a game/with spaces")))
        assertNotEquals(EpicIdentity.key("Game"), EpicIdentity.key("game"))
        assertFalse(EpicIdentity.validCacheKey("../epic-abc"))
        assertThrows(IllegalArgumentException::class.java) { EpicIdentity.key("bad\u0000id") }
    }

    @Test fun epicLibraryPreservesExistingLaunchCustomizationsAndValidatesPath() {
        val root = Files.createTempDirectory("vexa-epic-program").toFile()
        try {
            val guestDir = File(root, EpicIdentity.key("gtav")).apply { mkdirs() }
            val exe = File(guestDir, "bin/PlayGTAV.exe").apply {
                parentFile?.mkdirs()
                writeText("MZ")
            }
            val existing = GuestProgram(
                id = EpicIdentity.key("gtav"),
                title = "Old Title",
                summary = "",
                assetPath = "",
                fileName = "PlayGTAV.exe",
                args = listOf("-nobattleye"),
                env = listOf("DXVK_HUD=fps", "VEXA_EPIC_APP=old"),
                iconFile = "icon.png",
                workingDirectory = "bin",
            )
            val updated = EpicLibrary.buildProgram(
                EpicGame("gtav", "Grand Theft Auto V", installed = true, requiresLauncher = true, needsVerification = false, executable = exe.path),
                guestDir,
                existing,
            )
            assertEquals("bin/PlayGTAV.exe", updated.fileName)
            assertEquals(listOf("-nobattleye"), updated.args)
            assertEquals(listOf("DXVK_HUD=fps", "VEXA_EPIC_APP=gtav"), updated.env)
            assertEquals("bin", updated.workingDirectory)
            assertEquals("icon.png", updated.iconFile)

            val outside = File(root, "outside.exe").apply { writeText("MZ") }
            assertThrows(IllegalArgumentException::class.java) {
                EpicLibrary.buildProgram(
                    EpicGame("gtav", "Grand Theft Auto V", installed = true, requiresLauncher = false, needsVerification = false, executable = outside.path),
                    guestDir,
                    null,
                )
            }
        } finally {
            root.deleteRecursively()
        }
    }

    @Test fun dnsBridgeAuthenticatesTokenAndRejectsInvalidRequests() {
        val endpoint = EpicDnsBridge.start()
        val (portText, token) = endpoint.split(":", limit = 2)
        val port = portText.toInt()
        fun query(line: String): String =
            Socket("127.0.0.1", port).use { socket ->
                socket.soTimeout = 5000
                socket.getOutputStream().write((line + "\n").toByteArray())
                socket.getInputStream().bufferedReader().readLine()
            }
        assertEquals("127.0.0.1", query("$token 127.0.0.1"))
        assertEquals("ERROR", query("wrongtoken 127.0.0.1"))
        assertEquals("ERROR", query("$token bad/host"))
    }
}
