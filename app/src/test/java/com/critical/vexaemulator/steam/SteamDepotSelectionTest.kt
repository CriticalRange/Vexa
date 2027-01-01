package com.critical.vexaemulator.steam

import com.critical.vexaemulator.steam.library.InstalledSteamProgram
import com.critical.vexaemulator.steam.library.InstalledSteamPrograms
import com.critical.vexaemulator.steam.library.SteamDepotDownloader
import com.critical.vexaemulator.steam.library.SteamBuild
import `in`.dragonbra.javasteam.types.KeyValue
import org.junit.Assert.*
import org.junit.Test

class SteamDepotSelectionTest {
    private fun node(name: String, vararg children: KeyValue) = KeyValue(name).apply { this.children.addAll(children) }
    private fun depot(id: Int, os: String, arch: String = "64", dlc: Boolean = false) = node(id.toString(),
        node("config", KeyValue("oslist", os), KeyValue("osarch", arch)),
        node("manifests", node("public", KeyValue("gid", "123"))),
        KeyValue("dlcappid", if (dlc) "999" else "0"),
    )

    @Test fun quotedSteamArgumentsKeepSpacesAndWindowsPaths() {
        assertEquals(
            listOf("-game", "My Game", "C:\\games\\save", ""),
            SteamDepotDownloader.parseLaunchArguments("-game \"My Game\" C:\\games\\save \"\""),
        )
    }

    @Test fun windowsUsesUntaggedLauncherWithoutSelectingLinuxEntry() {
        val app = node("app", node("common", KeyValue("oslist", "windows,linux")),
            node("config", node("launch",
                node("0", KeyValue("executable", "Launcher.exe")),
                node("1", KeyValue("executable", "game.sh"), node("config", KeyValue("oslist", "linux"))))))
        assertEquals("Launcher.exe", SteamDepotDownloader.launchExecutable(app, "windows"))
        assertEquals("game.sh", SteamDepotDownloader.launchExecutable(app, "linux"))
    }

    @Test fun explicitWindowsEntryWinsOverUntaggedEntry() {
        val app = node("app", node("common", KeyValue("oslist", "windows")),
            node("config", node("launch",
                node("0", KeyValue("executable", "setup.exe")),
                node("1", KeyValue("executable", "Launcher.exe"), node("config", KeyValue("oslist", "windows"))))))
        assertEquals("Launcher.exe", SteamDepotDownloader.launchExecutable(app, "windows"))
        assertNull(SteamDepotDownloader.launchExecutable(app, "linux"))
    }

    @Test fun missingConfiguredWindowsLauncherDoesNotSilentlyChooseAnotherExecutable() {
        val root = java.nio.file.Files.createTempDirectory("vexa-steam-launch").toFile()
        try {
            // A valid alternative PE would previously be selected by the file
            // scan, discarding the official launcher's arguments and workdir.
            java.io.RandomAccessFile(java.io.File(root, "Game.exe"), "rw").use { output ->
                output.setLength(512)
                output.write(byteArrayOf(0x4d, 0x5a))
                output.seek(60)
                output.writeInt(Integer.reverseBytes(64))
                output.seek(64)
                output.write(byteArrayOf(0x50, 0x45, 0, 0, 0x64, 0x86.toByte()))
                output.seek(84)
                output.write(byteArrayOf(112, 0, 2, 0, 0x0b, 2))
            }
            assertEquals("Game.exe", SteamDepotDownloader.resolveExecutable(root, null, SteamBuild.Windows))
            val failure = runCatching {
                SteamDepotDownloader.resolveExecutable(root, "Launcher.exe", SteamBuild.Windows)
            }.exceptionOrNull()
            assertTrue(failure is IllegalStateException)
            assertTrue(failure!!.message!!.contains("Launcher.exe"))
        } finally { root.deleteRecursively() }
    }

    @Test fun linuxScriptLauncherResolvesToItsBinaryAndNeverToALibrary() {
        val root = java.nio.file.Files.createTempDirectory("vexa-steam-linux").toFile()
        try {
            fun elf(name: String, size: Int) = java.io.File(root, name).writeBytes(ByteArray(size).also {
                byteArrayOf(0x7f, 0x45, 0x4c, 0x46, 2, 1, 1).copyInto(it)
                it[16] = 3
                it[18] = 62
            })
            elf("deadcells", 100)
            elf("helper", 200)
            elf("libSDL2-2.0.so.0", 400)
            elf("sdl.hdll", 300)
            java.io.File(root, "deadcells.sh").writeText("#!/bin/bash\n./deadcells\n")
            assertEquals("deadcells", SteamDepotDownloader.resolveExecutable(root, "deadcells.sh", SteamBuild.Linux))
            assertEquals("helper", SteamDepotDownloader.resolveExecutable(root, null, SteamBuild.Linux))
            java.io.File(root, "helper").delete()
            assertEquals("deadcells", InstalledSteamPrograms.repairedFileName(root, "libSDL2-2.0.so.0", "linux"))
            assertEquals("Game.exe", InstalledSteamPrograms.repairedFileName(root, "Game.exe", "windows"))
        } finally { root.deleteRecursively() }
    }

    @Test fun linuxNeedsSharedFilesButNotWindowsOrUnownedDlc() {
        val app = node("app", node("common", KeyValue("oslist", "windows,linux")),
            node("depots", depot(1, "linux"), depot(2, ""), depot(3, "windows"), depot(4, "linux", dlc = true), depot(5, "linux", "32")))
        assertEquals(listOf(1, 2, 5), SteamDepotDownloader.linuxDepots(app, 100).map { it.depotId })
    }

    @Test fun neutralDepotDoesNotMakeWindowsOnlyGameInstallable() {
        val app = node("app", node("common", KeyValue("oslist", "windows")), node("depots", depot(1, "")))
        assertTrue(SteamDepotDownloader.linuxDepots(app, 100).isEmpty())
    }

    @Test fun missingPublicManifestIsNotDownloadable() {
        val app = node("app", node("common", KeyValue("oslist", "linux")), node("depots", node("1", node("config", KeyValue("oslist", "linux")))))
        assertTrue(SteamDepotDownloader.linuxDepots(app, 100).isEmpty())
    }

    @Test fun windowsBuildKeepsSharedFilesAndSkipsLinux() {
        val app =
            node(
                "app",
                node("common", KeyValue("oslist", "windows,linux")),
                node("depots", depot(1, "linux"), depot(2, ""), depot(3, "windows"), depot(4, "windows", dlc = true)),
            )
        assertEquals(listOf(2, 3), SteamDepotDownloader.windowsDepots(app, 100).map { it.depotId })
    }

    @Test fun linuxOnlyGameHasNoWindowsBuild() {
        val app = node("app", node("common", KeyValue("oslist", "linux")), node("depots", depot(1, "linux"), depot(2, "")))
        assertTrue(SteamDepotDownloader.windowsDepots(app, 100).isEmpty())
    }

    @Test fun windowsOnlySharedDepotIsAWindowsBuild() {
        val app = node("app", node("common", KeyValue("oslist", "windows")), node("depots", depot(1, "")))
        assertEquals(listOf(1), SteamDepotDownloader.windowsDepots(app, 100).map { it.depotId })
    }

    @Test fun windowsUsesEntitledDepotInsteadOfUnrelatedWindowsVariants() {
        val app = node("app", node("common", KeyValue("oslist", "windows")),
            node("depots", depot(1399721, "windows"), depot(1399723, "windows"),
                depot(1399725, "windows"), depot(10, "")))
        val candidates = SteamDepotDownloader.windowsDepots(app, 1399720)
        assertEquals(listOf(1399721, 10),
            SteamDepotDownloader.downloadDepots(candidates, setOf(1399721, 10), SteamBuild.Windows).map { it.depotId })
    }

    @Test fun windowsKeepsPlatformFallbackWhenPackageOmitsPlatformDepot() {
        val app = node("app", node("common", KeyValue("oslist", "windows")),
            node("depots", depot(1, "windows"), depot(2, ""), depot(3, "")))
        val candidates = SteamDepotDownloader.windowsDepots(app, 100)
        assertEquals(listOf(1, 2),
            SteamDepotDownloader.downloadDepots(candidates, setOf(2), SteamBuild.Windows).map { it.depotId })
    }

    @Test fun linuxStillAllowsPlatformDepotWhenPackageOmitsIt() {
        val app = node("app", node("common", KeyValue("oslist", "linux")),
            node("depots", depot(8, "linux"), depot(9, "")))
        val candidates = SteamDepotDownloader.linuxDepots(app, 100)
        assertEquals(listOf(8, 9),
            SteamDepotDownloader.downloadDepots(candidates, setOf(9), SteamBuild.Linux).map { it.depotId })
    }

    @Test fun linuxExcludesUnlicensedPlatformVariantsWhenEntitlementIsKnown() {
        val app = node("app", node("common", KeyValue("oslist", "linux")),
            node("depots", depot(8, "linux"), depot(9, "linux"), depot(10, "")))
        val candidates = SteamDepotDownloader.linuxDepots(app, 100)
        assertEquals(listOf(8, 10),
            SteamDepotDownloader.downloadDepots(candidates, setOf(8, 10), SteamBuild.Linux).map { it.depotId })
    }

    @Test fun peArchitectureUsesAllFourOffsetBytes() {
        val file = java.io.File.createTempFile("vexa-pe-offset", ".exe")
        try {
            java.io.RandomAccessFile(file, "rw").use { output ->
                val offset = 0x10080
                output.setLength(offset + 6L)
                output.seek(60)
                output.writeInt(Integer.reverseBytes(offset))
                output.seek(offset + 4L)
                output.write(byteArrayOf(0x64, 0x86.toByte()))
            }
            assertEquals(0, SteamDepotDownloader.peBitnessRank(file))
        } finally { file.delete() }
    }

    @Test fun hasBuildDetectsExplicitAndLegacyExecutableFormatsPerVariant() {
        val root = java.nio.file.Files.createTempDirectory("vexa-steam-variants").toFile()
        try {
            assertEquals("steam-100-linux", InstalledSteamPrograms.variantId(100, SteamBuild.Linux))
            assertEquals("steam-100-windows", InstalledSteamPrograms.variantId(100, SteamBuild.Windows))
            val legacyDir = java.io.File(root, "guests/steam-100").apply { mkdirs() }
            java.io.File(legacyDir, "game.x86_64").writeBytes(byteArrayOf(0x7f, 'E'.code.toByte(), 'L'.code.toByte(), 'F'.code.toByte()))
            val programs = listOf(
                InstalledSteamProgram(
                    id = "steam-100",
                    title = "Legacy Linux",
                    appId = 100,
                    relativePath = "guests/steam-100",
                    fileName = "game.x86_64",
                    os = "",
                ),
            )
            assertTrue(InstalledSteamPrograms.hasBuild(root, programs, 100, SteamBuild.Linux))
            assertFalse(InstalledSteamPrograms.hasBuild(root, programs, 100, SteamBuild.Windows))
            val both = programs + InstalledSteamProgram(
                id = InstalledSteamPrograms.variantId(100, SteamBuild.Windows),
                title = "Windows Variant",
                appId = 100,
                relativePath = "guests/steam-100-windows",
                fileName = "Game.exe",
                os = "windows",
            )
            assertTrue(InstalledSteamPrograms.hasBuild(root, both, 100, SteamBuild.Linux))
            assertTrue(InstalledSteamPrograms.hasBuild(root, both, 100, SteamBuild.Windows))
        } finally { root.deleteRecursively() }
    }
}
