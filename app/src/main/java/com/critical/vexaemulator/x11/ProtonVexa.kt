package com.critical.vexaemulator.x11

import android.content.Context
import android.hardware.display.DisplayManager
import android.system.Os
import android.view.Display
import com.critical.vexaemulator.epic.EpicIdentity
import com.critical.vexaemulator.runtime.LaunchRequest
import com.critical.vexaemulator.steam.SteamClientHost
import com.critical.vexaemulator.winedrv.WineSession
import java.io.File

/**
 * Proton VEXA: Wine as native ARM64 code; only the game itself is emulated.
 * Each game has a prefix of its own in compatdata-vexa.
 */
object ProtonVexa {
    /** Names Wine looks up, and the library in the APK that answers to each. */
    private val libraries = mapOf(
        "libvulkan.so.1" to "libvexavulkan.so",
        "libEGL.so.1" to "libvexaegl.so",
        "libvexagl.so" to "libvexagl.so",
        "libandroid-sysvshm.so" to "libvexasysvshm.so",
        "libasound.so" to "libvexaalsa.so",
        "libSDL2-2.0.so" to "libvexasdl.so",
        "libSDL2-2.0.so.0" to "libvexasdl.so",
        "libc++_shared.so" to "libc++_shared.so", // lsteamclient
    )

    fun root(context: Context) = File(context.filesDir, "proton-vexa")

    fun isInstalled(context: Context): Boolean = File(root(context), "VERSION").isFile

    /** What belongs to one game: its prefix and its home folder. */
    fun data(context: Context, appId: String) = File(context.filesDir, "compatdata-vexa/$appId")

    fun padFile(context: Context) = File(root(context), "tmp/vexa-pad")

    fun vsyncFile(context: Context) = File(root(context), "tmp/vexa-vsync")

    fun framesFile(context: Context) = File(root(context), "tmp/vexa-frames")

    fun prepare(context: Context, request: LaunchRequest, appId: String, rootfs: File): LaunchRequest {
        val root = root(context)
        require(isInstalled(context)) { "Proton VEXA is not on this phone: run ./gradlew assembleDebug with the phone connected" }
        val native = File(context.applicationInfo.nativeLibraryDir)
        linkLibraries(File(root, "lib"), native)
        val temporary = File(root, "tmp").apply { mkdirs() }
        Os.chmod(temporary.path, 448)
        val data = data(context, appId)
        val home = File(data, "home").apply { mkdirs() }
        val prefix = File(data, "pfx").apply { mkdirs() }
        if (SteamClientHost.isUsedBy(request.launchEnv)) SteamClientHost.furnish(context, prefix, home)
        padFile(context).writeBytes(ByteArray(0))
        return request.copy(
            rootfsPath = rootfs.path,
            thunkHostPath = File(context.filesDir, "thunks/host").path,
            thunkGuestPath = File(context.filesDir, "thunks/guest").path,
            launchEnv = environment(
                root = root.path, native = native.path, glHost = File(context.filesDir, "thunks/host/libGL-host.so").path, appId = appId, home = home.path, prefix = prefix.path,
                socket = File(rootfs, "tmp/.X11-unix/X0").path,
                version = File(root, "VERSION").readText().trim(),
                graphics = File(root, "dxvk/arm64ec").list().orEmpty().filter { it.endsWith(".dll") }.sorted(),
                padFile = padFile(context).path, vsyncFile = vsyncFile(context).path,
                refreshRate = refreshRate(context),
                overrides = request.launchEnv,
                desktop = WineSession.socket(context).path.takeIf { WineSession.isWanted(context, request.launchEnv) },
            ),
        )
    }

    /** The display's highest rate, which GameActivity asks for; FIFO swapchains keep to it. */
    internal fun refreshRate(context: Context): Float =
        context.getSystemService(DisplayManager::class.java)?.getDisplay(Display.DEFAULT_DISPLAY)
            ?.supportedModes?.maxOfOrNull { it.refreshRate } ?: 60f

    internal fun environment(
        root: String, native: String, glHost: String, appId: String, home: String, prefix: String, socket: String, version: String,
        graphics: List<String>, padFile: String, vsyncFile: String, refreshRate: Float, overrides: List<String>,
        desktop: String? = null,
    ): List<String> {
        val pinned = listOf(
            // The X server owns the screen; the worker needs no Surface.
            "VEXA_REAL_X11=1",
            "VEXA_WINE_ROOT=$root",
            "VEXA_WINE_VERSION=$version",
            "VEXA_X11_SOCKET=$socket",
            // Which driver Wine shows its windows with, and where winevexa.drv finds the app.
            "VEXA_GRAPHICS_DRIVER=${if (desktop != null) "vexa" else "x11"}",
            "VEXA_DRIVER_SOCKET=${desktop.orEmpty()}",
            "VEXA_PAD_FILE=$padFile",
            "VEXA_VSYNC_FILE=$vsyncFile",
            "VEXA_FRAMES_FILE=$root/tmp/vexa-frames",
            "VEXA_REFRESH_RATE=$refreshRate",
            // The shader cache and texture layers are in the APK, where Android's loader does not look for Wine.
            "VEXA_VULKAN_LAYER_PATH=$native",
            // OpenGL: libvexaegl.so and the translator it drives.
            "WINE_USE_EGL=1",
            "VEXA_GL_HOST=$glHost",
            "LD_PRELOAD=$native/libvexaexec.so",
            "LD_LIBRARY_PATH=$root/lib:$root/lib/wine/aarch64-unix",
            "PATH=$root/bin:/system/bin",
            "HOME=$home",
            "TMPDIR=$root/tmp",
            "DISPLAY=:0",
            "WINEPREFIX=$prefix",
            "WINELOADER=$root/bin/wine",
            "WINESERVER=$root/bin/wineserver",
            "WINEDLLPATH=$root/lib/wine",
            "HODLL=libwow64fex.dll",
            // The bundled X11 libraries were built for another directory.
            "FONTCONFIG_PATH=$root/etc/fonts",
            "XLOCALEDIR=$root/share/X11/locale",
            "XDG_CACHE_HOME=$root/tmp/cache",
        ) + if (EpicIdentity.validCacheKey(appId)) listOf(
            // Never a made-up Steam identity.
            "SteamAppId=0", "SteamGameId=0",
        ) else listOf("SteamAppId=$appId", "SteamGameId=$appId")
        // A launch's own choice wins over these.
        val defaults = listOf(
            "USER=steamuser",
            "LC_ALL=C.UTF-8",
            // The command line of an Epic game carries its sign-in code.
            if (EpicIdentity.validCacheKey(appId)) "WINEDEBUG=-all" else "WINEDEBUG=err+all,fixme-all",
            "DXVK_LOG_LEVEL=warn",
        )
        val pinnedKeys = pinned.map { it.substringBefore('=') }.toSet()
        val dlls = graphics.joinToString(",") { it.removeSuffix(".dll") }
        val asked = overrides.lastOrNull { it.startsWith("WINEDLLOVERRIDES=") }?.substringAfter('=')
        val ours = if (dlls.isEmpty()) null else "$dlls=n,b"
        // Wine reads the list from the left; the launch's own entries come first.
        val dllOverrides = listOfNotNull(asked?.takeIf { it.isNotBlank() }, ours).joinToString(";")
        val kept = overrides.filterNot {
            it.substringBefore('=') in pinnedKeys || it.startsWith("WINEDLLOVERRIDES=") || it.startsWith("PROTON_")
        }
        val keptKeys = kept.map { it.substringBefore('=') }.toSet()
        return defaults.filterNot { it.substringBefore('=') in keptKeys } + kept + pinned +
            (if (dllOverrides.isEmpty()) emptyList() else listOf("WINEDLLOVERRIDES=$dllOverrides"))
    }

    /** The APK's directory has another name after each installation, so the links are made anew. */
    private fun linkLibraries(directory: File, native: File) {
        directory.mkdirs()
        for ((name, target) in libraries) {
            val link = File(directory, name)
            val wanted = File(native, target).path
            if (runCatching { Os.readlink(link.path) }.getOrNull() == wanted) continue
            val fresh = File(directory, ".$name.new")
            fresh.delete()
            Os.symlink(wanted, fresh.path)
            Os.rename(fresh.path, link.path)
        }
    }
}
