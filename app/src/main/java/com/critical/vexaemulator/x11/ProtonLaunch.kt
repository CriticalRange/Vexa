package com.critical.vexaemulator.x11

import android.content.Context
import android.system.Os
import com.critical.vexaemulator.ui.VexaPrefs
import com.critical.vexaemulator.guest.GuestInstaller
import com.critical.vexaemulator.runtime.CompatibilitySettings
import com.critical.vexaemulator.runtime.GuestExecutableFormat
import com.critical.vexaemulator.runtime.GuestExecutableFormats
import com.critical.vexaemulator.runtime.LaunchRequest
import com.critical.vexaemulator.steam.SteamClientHost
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
        original: LaunchRequest,
        programId: String? = null,
    ): LaunchRequest {
        val steam = original.launchEnv.none { it.startsWith("VEXA_EPIC_APP=") } &&
            SteamClientHost.isNeeded(File(original.executablePath), original.launchEnv)
        val fast = original.copy(launchEnv = fastX87(original.launchEnv, File(original.executablePath)))
        val request = if (steam) fast.copy(launchEnv = SteamClientHost.prepare(context, fast.launchEnv)) else fast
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
        val epicApp = request.launchEnv.lastOrNull { it.startsWith("VEXA_EPIC_APP=") }?.substringAfter('=')
        val appId = if (epicApp != null) com.critical.vexaemulator.epic.EpicIdentity.key(epicApp) else
            request.launchEnv
                .lastOrNull { it.startsWith("SteamAppId=") }
                ?.substringAfter('=')
                ?.takeIf { it.matches(appIdPattern) && it.any { digit -> digit != '0' } }
                ?: throw IllegalArgumentException("Windows game needs a nonzero SteamAppId")
        // The client is not connected to Proton VEXA yet, so such a game stays on the x86 runtime.
        val native = !steam && ProtonVexa.isSelected(context, programId, request.launchEnv)
        val hudProgramId = programId ?: if (com.critical.vexaemulator.epic.EpicIdentity.validCacheKey(appId)) appId else "steam-$appId"
        val hudEnvironment = performanceHudEnvironment(
            VexaPrefs.detailedDxvkHudFor(hudProgramId), request.launchEnv,
        )
        if (native) {
            val prepared = ProtonVexa.prepare(context, request, appId, rootfs)
            return prepared.copy(
                launchEnv = prepared.launchEnv + ShaderPreparation.prepare(context, appId) +
                    textureEnvironment(context.filesDir, context.applicationInfo.nativeLibraryDir, appId) + hudEnvironment,
            )
        }
        val home = File(context.filesDir, "compatdata/$appId/home").apply { mkdirs() }
        val prefix = File(context.filesDir, "compatdata/$appId/pfx")
        val temporary = File(context.filesDir, "wtmp").apply { mkdirs() }
        Os.chmod(temporary.path, 448)
        GuestInstaller.ensureCompatibilityHelper(context, rootfs)
        val epicBackend = if (epicApp != null) com.critical.vexaemulator.epic.LegendaryBackend.install(context, rootfs) else null
        (configured + request.launchEnv).lastOrNull { it.startsWith("VEXA_PROTON_PATH=") }?.substringAfter('=')?.let {
            GuestInstaller.ensureWindowsGraphics(context, File(it), appId, File(request.executablePath))
        }
        val shaderEnvironment = ShaderPreparation.prepare(context, appId)
        val textureEnvironment = textureEnvironment(context.filesDir, context.applicationInfo.nativeLibraryDir, appId)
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
                ) + "VEXA_REFRESH_RATE=${ProtonVexa.refreshRate(context)}" + shaderEnvironment + textureEnvironment + hudEnvironment + if (epicBackend != null) listOf(
                    GuestNetworkSnapshot.prepare(context),
                    "VEXA_EPIC_GAMES_ROOT=${File(context.filesDir, "guests").path}",
                    "LEGENDARY_CONFIG_PATH=${com.critical.vexaemulator.epic.LegendaryBackend.config(context).path}",
                    "PYTHONPATH=${epicBackend.path}:${File(rootfs, "opt/vexa").path}",
                    "PYTHONDONTWRITEBYTECODE=1",
                    "EPIC_DNS_BRIDGE=${com.critical.vexaemulator.epic.EpicDnsBridge.start()}",
                ) else emptyList(),
        )
    }

    internal fun performanceHudEnvironment(enabled: Boolean, overrides: List<String>): List<String> =
        if (enabled && overrides.none { it.startsWith("DXVK_HUD=") }) listOf("DXVK_HUD=fps,cpuload,gpuload,compiler,left=20") else emptyList()

    /** Shared with native ELF launches; each stable game identity owns its cache. */
    internal fun textureEnvironment(files: File, nativeLibraries: String, gameKey: String): List<String> {
        require(gameKey.matches(Regex("[A-Za-z0-9_-]{1,128}"))) { "Invalid texture cache game identity" }
        // The encoder of version 2 made wrong colors. The layer checks the version too; this frees the space.
        File(files, "texturecache/$gameKey/v2").deleteRecursively()
        val cache = File(files, "texturecache/$gameKey/v3").apply {
            check(isDirectory || mkdirs()) { "Cannot create texture cache: $path" }
        }
        return listOf(
            "VEXA_BCN_CACHE_DIR=${cache.path}",
            "VEXA_BCN_DISK_MB=2048",
            "VEXA_BCN_GPU_MB=64",
            "VEXA_BCN_WORK_MB=32",
            "VEXA_VULKAN_LAYER_PATH=$nativeLibraries",
            "ENABLE_BCN_COMPUTE=1",
            "BCN_TRANSCODE_TO_ASTC=1",
            "BCN_TRANSCODE_TO_ETC2=0",
            "BCN_PROFILE_TRANSFERS=0",
            "BCN_PROFILE_MORE_TRANSFERS=0",
            "BCN_SAMPLE_GPU_COUNTERS=0",
        )
    }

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
                "VEXA_REAL_X11=1",
                "VEXA_PROTON_DISPLAY_BACKEND=external-x11",
                "VEXA_X11_VULKAN=1",
                "VEXA_PROTON_ROOTFS=$rootfs",
                "VEXA_X11_SOCKET=$socket",
                "PROTON_NO_FSYNC=1",
                "PROTON_USE_XALIA=0",
                "PROTON_USE_ARM64=0",
            ) + if (com.critical.vexaemulator.epic.EpicIdentity.validCacheKey(appId)) listOf(
                "SteamAppId=0", "SteamGameId=0", "VEXA_COMPAT_ID=$appId",
            ) else listOf("SteamAppId=$appId", "SteamGameId=$appId")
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
        ).filterNot { it.substringBefore('=') in explicitKeys } else if (com.critical.vexaemulator.epic.EpicIdentity.validCacheKey(appId)) listOf(
            "PROTON_LOG=0",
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

    /**
     * 32-bit Windows code does much of its arithmetic on the x87, and FEX's exact 80-bit emulation of that
     * runs in software: Dead Cells' sound mixing held up every sixth frame. Windows starts programs
     * with the x87 set to 53 bits, which is what the fast mode calculates with.
     */
    internal fun fastX87(environment: List<String>, executable: File): List<String> =
        if (environment.any { it.startsWith("FEX_X87REDUCEDPRECISION=") } || !GuestExecutableFormats.is32BitWindows(executable)) environment
        else environment + "FEX_X87REDUCEDPRECISION=1"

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
