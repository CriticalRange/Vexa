package com.critical.vexaemulator.x11

import android.content.Context
import com.critical.vexaemulator.ui.VexaPrefs
import com.critical.vexaemulator.epic.EpicIdentity
import com.critical.vexaemulator.epic.LegendaryBackend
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

    suspend fun prepare(
        context: Context,
        original: LaunchRequest,
        programId: String? = null,
    ): LaunchRequest {
        val epicApp = original.launchEnv.lastOrNull { it.startsWith("VEXA_EPIC_APP=") }?.substringAfter('=')
        val steam = epicApp == null && SteamClientHost.isNeeded(File(original.executablePath), original.launchEnv)
        val fast = original.copy(launchEnv = fastX87(original.launchEnv, File(original.executablePath)))
        val request = if (steam) fast.copy(launchEnv = SteamClientHost.prepare(context, fast.launchEnv)) else fast
        val appId = if (epicApp != null) EpicIdentity.key(epicApp) else
            request.launchEnv
                .lastOrNull { it.startsWith("SteamAppId=") }
                ?.substringAfter('=')
                ?.takeIf { it.matches(appIdPattern) && it.any { digit -> digit != '0' } }
                ?: throw IllegalArgumentException("Windows game needs a nonzero SteamAppId")
        val hudProgramId = programId ?: if (epicApp != null) appId else "steam-$appId"
        val prepared = ProtonVexa.prepare(context, request, appId, File(context.filesDir, LegendaryBackend.TOOLS))
        val environment = prepared.launchEnv + ShaderPreparation.prepare(context, appId) +
            textureEnvironment(context.filesDir, context.applicationInfo.nativeLibraryDir, appId) +
            performanceHudEnvironment(VexaPrefs.detailedDxvkHudFor(hudProgramId), request.launchEnv)
        return prepared.copy(
            launchEnv = if (epicApp == null) environment
            else LegendaryBackend.prepareLaunch(context, epicApp, ProtonVexa.data(context, appId), environment),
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

    /**
     * 32-bit Windows code does much of its arithmetic on the x87, and FEX's exact 80-bit emulation of that
     * runs in software: Dead Cells' sound mixing held up every sixth frame. Windows starts programs
     * with the x87 set to 53 bits, which is what the fast mode calculates with.
     */
    internal fun fastX87(environment: List<String>, executable: File): List<String> =
        if (environment.any { it.startsWith("FEX_X87REDUCEDPRECISION=") } || !GuestExecutableFormats.is32BitWindows(executable)) environment
        else environment + "FEX_X87REDUCEDPRECISION=1"
}
