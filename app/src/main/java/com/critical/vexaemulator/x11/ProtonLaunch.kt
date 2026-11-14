package com.critical.vexaemulator.x11

import android.content.Context
import android.system.Os
import com.critical.vexaemulator.ui.VexaPrefs
import com.critical.vexaemulator.guest.GuestInstaller
import com.critical.vexaemulator.runtime.CompatibilitySettings
import com.critical.vexaemulator.runtime.GuestExecutableFormat
import com.critical.vexaemulator.runtime.GuestExecutableFormats
import com.critical.vexaemulator.runtime.LaunchRequest
import java.io.File

/** PE launches stay on the 1280×720 X screen until a game is opened and sized. */
object ProtonLaunch {
    const val SCREEN_WIDTH = 1280
    const val SCREEN_HEIGHT = 720

    private val appIdPattern = Regex("[0-9]{1,20}")

    fun isWindowsExecutable(request: LaunchRequest): Boolean =
        GuestExecutableFormats.detect(File(request.executablePath)) == GuestExecutableFormat.PE

    fun prepare(
        context: Context,
        request: LaunchRequest,
        programId: String? = null,
    ): LaunchRequest {
        val configured = CompatibilitySettings.environment(context)
        val configuredRoot =
            (configured + request.launchEnv)
                .lastOrNull { it.startsWith("VEXA_PROTON_ROOTFS=") }
                ?.substringAfter('=')
                ?.takeIf { it.isNotBlank() }
        val rootfs = File(configuredRoot ?: File(context.filesDir, "proton-rootfs").path).canonicalFile
        val files = context.filesDir.canonicalFile
        require(rootfs.path.startsWith(files.path + File.separator) && rootfs.isDirectory) {
            "Install the Proton rootfs in ${File(context.filesDir, "proton-rootfs")}"
        }
        val appId =
            request.launchEnv
                .lastOrNull { it.startsWith("SteamAppId=") }
                ?.substringAfter('=')
                ?.takeIf { it.matches(appIdPattern) && it.any { digit -> digit != '0' } }
                ?: throw IllegalArgumentException("Windows game needs a nonzero SteamAppId")
        val home = File(context.filesDir, "compatdata/$appId/home").apply { mkdirs() }
        val prefix = File(context.filesDir, "compatdata/$appId/pfx")
        val temporary = File(context.filesDir, "wtmp").apply { mkdirs() }
        Os.chmod(temporary.path, 448)
        GuestInstaller.ensureCompatibilityHelper(context, rootfs)
        GuestInstaller.ensureGameGraphics(context, appId, File(request.executablePath))
        val shaderEnvironment = ShaderPreparation.prepare(context, appId)
        val hudEnvironment = performanceHudEnvironment(
            VexaPrefs.detailedDxvkHudFor(programId ?: "steam-$appId"), request.launchEnv,
        )
        return request.copy(
            rootfsPath = rootfs.path,
            thunkHostPath = File(context.filesDir, "thunks/host").path,
            thunkGuestPath = File(context.filesDir, "thunks/guest").path,
            launchEnv =
                sessionEnv(
                    rootfs = rootfs.path,
                    appId = appId,
                    home = home.path,
                    prefix = prefix.path,
                    temporary = temporary.path,
                    socket = File(rootfs, "tmp/.X11-unix/X0").path,
                    overrides = request.launchEnv,
                ) + shaderEnvironment + hudEnvironment,
        )
    }

    internal fun performanceHudEnvironment(enabled: Boolean, overrides: List<String>): List<String> =
        if (enabled && overrides.none { it.startsWith("DXVK_HUD=") }) listOf("DXVK_HUD=full") else emptyList()

    internal fun sessionEnv(
        rootfs: String,
        appId: String,
        home: String,
        prefix: String,
        temporary: String,
        socket: String,
        overrides: List<String>,
    ): List<String> {
        val pinned =
            listOf(
                "DISPLAY=:0",
                "HOME=$home",
                "PATH=/usr/bin:/bin",
                "WINEPREFIX=$prefix",
                "TMPDIR=$temporary",
                "SteamAppId=$appId",
                "SteamGameId=$appId",
                "VEXA_REAL_X11=1",
                "VEXA_PROTON_DISPLAY_BACKEND=external-x11",
                "VEXA_X11_VULKAN=1",
                "VEXA_PROTON_ROOTFS=$rootfs",
                "VEXA_X11_SOCKET=$socket",
                "PROTON_NO_FSYNC=1",
                "PROTON_USE_XALIA=0",
                "PROTON_USE_ARM64=0",
            )
        // ESYNC is opt-in until device/game validation; unlike FSYNC it is not
        // blocked by our Android futex_waitv fallback.
        val esync = overrides.lastOrNull { it.startsWith("PROTON_NO_ESYNC=") }
            ?.substringAfter('=') ?: if (appId in setOf("291550", "203160")) "0" else "1"
        require(esync == "0" || esync == "1") { "PROTON_NO_ESYNC must be 0 or 1" }
        val pinnedKeys = pinned.map { it.substringBefore('=') }.toSet()
        val explicitKeys = overrides.map { it.substringBefore('=') }.toSet()
        val gameDefaults = if (appId == "291550") listOf(
            "VEXA_WINE_DIRECT_SYSCALLS=1",
            "FEX_NEEDSSECCOMP=1",
            // AIR's native extensions modify executable code without a full
            // protection transition; revalidate translated blocks on entry.
            "FEX_SMCCHECKS=full",
            "WINEDLLOVERRIDES=winepulse.drv=d",
        ).filterNot { it.substringBefore('=') in explicitKeys } else if (appId == "203160") listOf(
            "WINEDEBUG=-all",
        ).filterNot { it.substringBefore('=') in explicitKeys } else emptyList()
        val kept = (gameDefaults + overrides).filterNot { it.substringBefore('=') in pinnedKeys || it.startsWith("PROTON_NO_ESYNC=") }
        val libraries = glxOncePreload(kept).split(":")
        // Wine nsiproxy leaks its interface-list lock when Android denies
        // glibc's route-netlink enumeration. Use the permitted kernel ioctl.
        val compatibility = if (appId in setOf("291550", "203160")) listOf("libvexa_netif.so") else emptyList()
        val preload = "LD_PRELOAD=" + (compatibility + libraries.filterNot {
            it.substringAfterLast('/') in compatibility
        }).joinToString(":")
        return kept.filterNot { it.startsWith("LD_PRELOAD=") } + pinned + "PROTON_NO_ESYNC=$esync" + preload
    }

    /** Same-thread winex11 GL once must not wait on itself. Guest path, prepended. */
    internal fun glxOncePreload(overrides: List<String>): String {
        // A soname lets each guest ELF loader select its own ABI from the rootfs.
        val library = "libvexa_glxonce.so"
        val previous =
            overrides
                .lastOrNull { it.startsWith("LD_PRELOAD=") }
                ?.substringAfter('=')
                .orEmpty()
        val parts = previous.split(Regex("[:\\s]+")).filter {
            it.isNotEmpty() && it.substringAfterLast('/') != library
        }
        return (listOf(library) + parts).joinToString(":")
    }
}
