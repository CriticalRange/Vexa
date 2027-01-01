package com.critical.vexaemulator.x11

import android.content.Context
import android.hardware.display.DisplayManager
import android.system.Os
import android.view.Display
import com.critical.vexaemulator.logging.LogCategory
import com.critical.vexaemulator.logging.LogLevel
import com.critical.vexaemulator.logging.VexaLogger
import com.critical.vexaemulator.runtime.LaunchRequest
import com.critical.vexaemulator.ui.VexaPrefs
import java.io.File
import java.nio.file.FileVisitResult
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.SimpleFileVisitor
import java.nio.file.StandardCopyOption
import java.nio.file.attribute.BasicFileAttributes

/**
 * Proton VEXA: Wine as native ARM64 code; only the game itself is emulated.
 *
 * It keeps its own prefixes in compatdata-vexa, beside the x86 runtime's compatdata, which it only
 * ever reads. The game's saves are copied over once, when its prefix here is made. After that the
 * two sets go separate ways, and the setting says so.
 */
object ProtonVexa {
    const val RUNTIME = "VEXA_PROTON_RUNTIME=arm64"
    private const val SAVES_STAMP = ".vexa-saves"

    /** Names Wine looks up, and the library in the APK that answers to each. */
    private val libraries = mapOf(
        "libvulkan.so.1" to "libvexavulkan.so",
        "libandroid-sysvshm.so" to "libvexasysvshm.so",
        "libasound.so" to "libvexaalsa.so",
        "libSDL2-2.0.so" to "libvexasdl.so",
        "libSDL2-2.0.so.0" to "libvexasdl.so",
    )

    fun root(context: Context) = File(context.filesDir, "proton-vexa")

    fun isInstalled(context: Context): Boolean = File(root(context), "VERSION").isFile

    /** Epic's sign-in and launcher steps are Python scripts that exist only in the x86 runtime. */
    fun isSelected(context: Context, programId: String?, environment: List<String>): Boolean {
        if (environment.any { it.startsWith("VEXA_EPIC_APP=") }) return false
        val explicit = environment.lastOrNull { it.startsWith("VEXA_PROTON_RUNTIME=") }
        if (explicit != null) return explicit == RUNTIME
        return programId != null && VexaPrefs.protonVexaFor(programId) && isInstalled(context)
    }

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
        val data = File(context.filesDir, "compatdata-vexa/$appId")
        val home = File(data, "home").apply { mkdirs() }
        val prefix = File(data, "pfx").apply { mkdirs() }
        val copied = seedSaves(File(context.filesDir, "compatdata/$appId/pfx"), prefix)
        if (copied > 0) VexaLogger.log(
            LogLevel.INFO, LogCategory.BOOT,
            "Copied this game's saves to Proton VEXA. From now on the two runtimes keep separate saves",
            mapOf("files" to copied.toString()),
        )
        padFile(context).writeBytes(ByteArray(0))
        return request.copy(
            rootfsPath = rootfs.path,
            thunkHostPath = File(context.filesDir, "thunks/host").path,
            thunkGuestPath = File(context.filesDir, "thunks/guest").path,
            launchEnv = environment(
                root = root.path, native = native.path, appId = appId, home = home.path, prefix = prefix.path,
                socket = File(rootfs, "tmp/.X11-unix/X0").path,
                version = File(root, "VERSION").readText().trim(),
                graphics = File(root, "dxvk/arm64ec").list().orEmpty().filter { it.endsWith(".dll") }.sorted(),
                padFile = padFile(context).path, vsyncFile = vsyncFile(context).path,
                refreshRate = refreshRate(context),
                overrides = request.launchEnv,
            ),
        )
    }

    /** The display's highest rate, which GameActivity asks for; FIFO swapchains keep to it. */
    internal fun refreshRate(context: Context): Float =
        context.getSystemService(DisplayManager::class.java)?.getDisplay(Display.DEFAULT_DISPLAY)
            ?.supportedModes?.maxOfOrNull { it.refreshRate } ?: 60f

    internal fun environment(
        root: String, native: String, appId: String, home: String, prefix: String, socket: String, version: String,
        graphics: List<String>, padFile: String, vsyncFile: String, refreshRate: Float, overrides: List<String>,
    ): List<String> {
        val pinned = listOf(
            RUNTIME,
            // The X server owns the screen; the worker needs no Surface.
            "VEXA_REAL_X11=1",
            "VEXA_WINE_ROOT=$root",
            "VEXA_WINE_VERSION=$version",
            "VEXA_X11_SOCKET=$socket",
            "VEXA_PAD_FILE=$padFile",
            "VEXA_VSYNC_FILE=$vsyncFile",
            "VEXA_FRAMES_FILE=$root/tmp/vexa-frames",
            "VEXA_REFRESH_RATE=$refreshRate",
            // The shader cache and texture layers are in the APK, where Android's loader does not look for Wine.
            "VEXA_VULKAN_LAYER_PATH=$native",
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
            "SteamAppId=$appId",
            "SteamGameId=$appId",
        )
        // A launch's own choice wins over these.
        val defaults = listOf(
            "USER=steamuser",
            "LC_ALL=C.UTF-8",
            "WINEDEBUG=err+all,fixme-all",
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

    /**
     * Copies the user folders (Documents, Saved Games, AppData) of an x86 prefix into a new one.
     * The source is only read. Returns the number of files; zero when it was done before.
     */
    internal fun seedSaves(source: File, target: File): Int {
        val stamp = File(target, SAVES_STAMP)
        if (stamp.isFile) return 0
        val users = File(source, "drive_c/users").toPath()
        var copied = 0
        if (Files.isDirectory(users)) {
            val destination = File(target, "drive_c/users").toPath()
            Files.walkFileTree(users, object : SimpleFileVisitor<Path>() {
                override fun preVisitDirectory(directory: Path, attributes: BasicFileAttributes): FileVisitResult {
                    val name = directory.fileName.toString()
                    if (name.equals("Temp", true) || name.equals("INetCache", true)) return FileVisitResult.SKIP_SUBTREE
                    Files.createDirectories(destination.resolve(users.relativize(directory).toString()))
                    return FileVisitResult.CONTINUE
                }

                // Links are not followed: they lead out of the prefix.
                override fun visitFile(file: Path, attributes: BasicFileAttributes): FileVisitResult {
                    val copy = destination.resolve(users.relativize(file).toString())
                    if (attributes.isRegularFile && !Files.exists(copy)) {
                        Files.copy(file, copy, StandardCopyOption.COPY_ATTRIBUTES)
                        ++copied
                    }
                    return FileVisitResult.CONTINUE
                }
            })
        }
        target.mkdirs()
        stamp.writeText("$copied\n")
        return copied
    }
}
