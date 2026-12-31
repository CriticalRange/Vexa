package com.critical.vexaemulator.guest

import android.content.Context
import android.system.Os
import com.critical.vexaemulator.logging.LogCategory
import com.critical.vexaemulator.logging.LogLevel
import com.critical.vexaemulator.logging.VexaLogger
import com.critical.vexaemulator.runtime.LaunchRequest
import com.critical.vexaemulator.steam.SteamworksHost
import java.io.File
import java.io.RandomAccessFile

object GuestInstaller {
    private const val RUNTIME_STAMP = "vexa-graphics-1"

    fun install(context: Context, program: GuestProgram): LaunchRequest {
        val root = context.filesDir
        ensureRuntime(context, root)
        val guestDir = File(root, "guests/${program.id}").apply { mkdirs() }
        val workDir = File(guestDir, program.workingDirectory.replace('\\', '/')).canonicalFile
        require(workDir == guestDir.canonicalFile || workDir.path.startsWith(guestDir.canonicalPath + File.separator)) {
            "Working directory is outside the guest folder"
        }
        require(workDir.isDirectory) { "Working directory not found: $workDir" }
        val executable = File(guestDir, program.fileName)
        if (program.preinstalled) {
            if (!executable.isFile) {
                throw IllegalStateException("Missing ${executable.absolutePath}")
            }
            guestDir.listFiles()?.forEach { file ->
                file.setReadable(true, false)
            }
        } else {
            context.assets.open(program.assetPath).use { input ->
                executable.outputStream().use { output -> input.copyTo(output) }
            }
        }
        // Keep the existing native-game stub policy out of Windows installs:
        // Proton must retain its own real Steam files and prefix contents.
        val nativeElf = executable.inputStream().use { input ->
            val ident = ByteArray(4)
            input.read(ident) == 4 && ident.contentEquals(byteArrayOf(0x7f, 69, 76, 70))
        }
        val steamStubCount = if (nativeElf) installSteamStub(context, root, guestDir) else 0
        if (steamStubCount > 0) {
            VexaLogger.log(
                LogLevel.INFO,
                LogCategory.BOOT,
                "Steam API stub installed",
                mapOf("program" to program.id, "libraries" to steamStubCount.toString())
            )
        }
        executable.setReadable(true, false)
        executable.setExecutable(true, false)
        val programEnv = if (program.preinstalled && program.env.none { it.startsWith("HOME=") }) {
            program.env + "HOME=${guestDir.absolutePath}"
        } else {
            program.env
        }
        // Steam titles ship .sh launchers that export LD_LIBRARY_PATH=<exe dir>
        // because their bundled libraries sit next to the binary. We exec the
        // ELF directly, so mirror the executable's directory into the path.
        val libDir = program.fileName.replace('\\', '/').substringBeforeLast('/', "").ifEmpty { "." }
        val baseEnv = run {
            val index = programEnv.indexOfFirst { it.startsWith("LD_LIBRARY_PATH=") }
            if (index < 0) return@run programEnv + "LD_LIBRARY_PATH=$libDir"
            val paths = programEnv[index].substringAfter('=').split(':')
            if (libDir in paths) programEnv
            else programEnv.toMutableList().apply {
                set(index, "LD_LIBRARY_PATH=" + (listOf(libDir) + paths).joinToString(":"))
            }
        }
        val rootfs = File(root, "rootfs").apply { mkdirs() }
        val thunkHost = File(root, "thunks/host").apply { mkdirs() }
        val thunkGuest = File(root, "thunks/guest").apply { mkdirs() }
        val artifacts = File(root, "artifacts/${program.id}").apply {
            mkdirs()
            File(this, "guest_stdout.log").delete()
            File(this, "fex_stderr.log").delete()
        }
        // Guest execve() support: FEX re-executes VEXA_REEXEC (the trampoline in
        // nativeLibraryDir) instead of /proc/self/exe, and the trampoline reads
        // these VEXA_* vars from the inherited guest envp to rebuild the launch.
        val loaderEnv = listOf(
            "VEXA_REEXEC=${context.applicationInfo.nativeLibraryDir}/libvexaloader.so",
            "VEXA_ROOTFS=${rootfs.absolutePath}",
            "VEXA_THUNK_HOST=${thunkHost.absolutePath}",
            "VEXA_THUNK_GUEST=${thunkGuest.absolutePath}",
            "VEXA_WORKDIR=${workDir.absolutePath}",
            "VEXA_ARTIFACTS=${artifacts.absolutePath}",
        )
        val epic = baseEnv.any { it.startsWith("VEXA_EPIC_APP=") }
        val launchEnv = withRuntimeDir(rootfs, baseEnv) +
            (if (epic) emptyList() else SteamworksHost.launchEnvironment(context, baseEnv)) + loaderEnv

        return LaunchRequest(
            executablePath = executable.absolutePath,
            rootfsPath = rootfs.absolutePath,
            thunkHostPath = thunkHost.absolutePath,
            thunkGuestPath = thunkGuest.absolutePath,
            workingDirectory = workDir.absolutePath,
            artifactDirectory = artifacts.absolutePath,
            launchArgs = program.args,
            launchEnv = launchEnv,
        )
    }

    // Every discoverable x86_64 libsteam_api is replaced with a stub that reports a
    // running, logged-in Steam. The original library is kept next to it as .real.
    private fun installSteamStub(context: Context, root: File, guestDir: File): Int {
        val targets = buildList<File> {
            guestDir.walkTopDown()
                .filter { it.isFile && it.name == "libsteam_api.so" }
                .forEach(::add)
            add(File(root, "rootfs/usr/lib/x86_64-linux-gnu/libsteam_api.so"))
        }.distinctBy { it.absolutePath }

        var installed = 0
        targets.forEach { target ->
            if (!target.isFile) return@forEach
            val header = ByteArray(20)
            val isAmd64 = target.inputStream().use { input ->
                input.read(header) == header.size &&
                    header[0] == 0x7f.toByte() && header[1] == 'E'.code.toByte() &&
                    header[2] == 'L'.code.toByte() && header[3] == 'F'.code.toByte() &&
                    header[4] == 2.toByte() && header[5] == 1.toByte() &&
                    header[18] == 62.toByte() && header[19] == 0.toByte()
            }
            // The bundled Steam stub is amd64. Never overwrite an i386 DLL.
            if (!isAmd64) return@forEach
            val backup = File(target.parentFile, "libsteam_api.so.real")
            if (!backup.exists()) target.copyTo(backup)
            context.assets.open("guests/libsteam_api_stub.so").use { input ->
                target.outputStream().use { output -> input.copyTo(output) }
            }
            target.setReadable(true, false)
            installed += 1
        }
        return installed
    }

    private fun withRuntimeDir(rootfs: File, env: List<String>): List<String> {
        val hasDisplay = env.any { it.startsWith("DISPLAY=") && it.substringAfter("=").isNotEmpty() }
        if (!hasDisplay || env.any { it.startsWith("XDG_RUNTIME_DIR=") }) return env
        // Wayland's client library exits when this is unset or not mode 0700.
        // The directory stays empty: there is no Wayland socket here.
        val runtime = File(rootfs, "tmp/vexa-xdg")
        runtime.mkdirs()
        runCatching { Os.chmod(runtime.absolutePath, 448) }
        return env + "XDG_RUNTIME_DIR=/tmp/vexa-xdg"
    }

    @Synchronized
    fun ensureCompatibilityHelper(context: Context, rootfs: File) {
        val selected = rootfs.canonicalFile
        require(selected.path.startsWith(context.filesDir.canonicalPath + File.separator)) {
            "Compatibility helper rootfs must be app-private"
        }
        // Install launch support independently of the graphics content stamp.
        // Prefixes and user-supplied Proton distributions are never restaged here.
        val session = File(selected, "opt/vexa/proton_session.py")
        // Install both guest ABIs into loader search directories. LD_PRELOAD uses
        // the soname so Wine's 32-bit children never inherit a 64-bit ELF path.
        for ((arch, multiarch) in listOf("x86_64" to "x86_64-linux-gnu", "i386" to "i386-linux-gnu")) {
            for (helper in listOf("glxonce", "netif", "netaddr")) {
                val library = File(selected, "usr/lib/$multiarch/libvexa_$helper.so")
                val bytes = context.assets.open("compat/$helper/$arch/libvexa_$helper.so").use { it.readBytes() }
                if (!library.isFile || !library.readBytes().contentEquals(bytes)) {
                    library.parentFile?.mkdirs()
                    library.writeBytes(bytes)
                    library.setReadable(true, false)
                }
            }
        }
        // Wine uses the same ALSA/OpenAL bridge as native Linux games. Refresh
        // the separate Proton rootfs too, without restaging prefixes or Wine.
        for (multiarch in listOf("x86_64-linux-gnu", "i386-linux-gnu")) {
            val audio = File(selected, "usr/lib/$multiarch/libasound.so.2").canonicalFile
            require(audio.path.startsWith(selected.path + File.separator)) { "ALSA bridge path must remain inside rootfs" }
            val audioBytes = context.assets.open("runtime/rootfs/usr/lib/$multiarch/libasound.so.2").use { it.readBytes() }
            if (!audio.isFile || !audio.readBytes().contentEquals(audioBytes)) {
                audio.parentFile?.mkdirs()
                audio.writeBytes(audioBytes)
                audio.setReadable(true, false)
            }
        }
        for (name in listOf("proton_session.py", "rockstar_cef.py")) {
            val helper = File(session.parentFile, name)
            val bytes = context.assets.open("compat/$name").use { it.readBytes() }
            if (!helper.isFile || !helper.readBytes().contentEquals(bytes)) {
                helper.parentFile?.mkdirs()
                helper.writeBytes(bytes)
                helper.setReadable(true, false)
            }
        }
    }

    /** Refresh the validated PE32 graphics pair without changing the user's Proton distribution. */
    @Synchronized
    fun ensureGameGraphics(context: Context, appId: String, executable: File) {
        if (appId != "203160" || !executable.name.equals("TombRaider.exe", ignoreCase = true)) return
        val game = executable.canonicalFile
        val guests = File(context.filesDir, "guests").canonicalFile
        require(game.path.startsWith(guests.path + File.separator)) { "Game graphics must remain app-private" }
        val pe32 = RandomAccessFile(game, "r").use { input ->
            if (input.length() < 64) return@use false
            input.seek(60)
            val offset = Integer.reverseBytes(input.readInt()).toLong() and 0xffffffffL
            if (offset < 64 || offset > input.length() - 26) return@use false
            input.seek(offset)
            input.readInt() == 0x50450000 && java.lang.Short.reverseBytes(input.readShort()).toInt() == 0x14c
        }
        if (!pe32) return
        val directory = game.parentFile ?: return
        val backup = File(context.filesDir, "compatdata/$appId/graphics-before-vexa").apply { mkdirs() }
        for (name in listOf("d3d11.dll", "dxgi.dll")) {
            val target = File(directory, name).canonicalFile
            require(target.parentFile == directory) { "Graphics DLL must remain beside the game" }
            val bytes = context.assets.open("compat/dxvk/i386/$name").use { it.readBytes() }
            if (target.isFile && target.readBytes().contentEquals(bytes)) continue
            val original = File(backup, name)
            if (target.isFile && !original.exists()) target.copyTo(original)
            val temporary = File(directory, ".$name.vexa-tmp")
            temporary.writeBytes(bytes)
            Os.rename(temporary.path, target.path)
            target.setReadable(true, false)
        }
        File(directory, ".vexa-dxvk.json").writeBytes(
            context.assets.open("compat/dxvk/provenance.json").use { it.readBytes() },
        )
    }

    @Synchronized
    fun ensureRuntime(context: Context, root: File = context.filesDir) {
        ensureCompatibilityHelper(context, File(root, "rootfs"))
        val stamp = File(root, "runtime.stamp")
        // runtime/STAMP carries a content hash, so updated thunks/rootfs replace the old copy.
        val expected = runCatching {
            context.assets.open("runtime/STAMP").bufferedReader().use { it.readText().trim() }
        }.getOrDefault(RUNTIME_STAMP)
        if (stamp.isFile && stamp.readText() == expected) {
            return
        }
        if (context.assets.list("runtime").isNullOrEmpty()) {
            return
        }
        copyAssetTree(context, "runtime/rootfs", File(root, "rootfs"))
        copyAssetTree(context, "runtime/thunks", File(root, "thunks"))
        stamp.writeText(expected)
    }

    private fun copyAssetTree(context: Context, assetPath: String, dest: File) {
        val children = context.assets.list(assetPath) ?: return
        if (children.isEmpty()) {
            try {
                context.assets.open(assetPath).use { input ->
                    dest.parentFile?.mkdirs()
                    dest.outputStream().use { output -> input.copyTo(output) }
                }
                dest.setReadable(true, false)
            } catch (_: Exception) {
                dest.mkdirs()
            }
            return
        }
        dest.mkdirs()
        for (child in children) {
            copyAssetTree(context, "$assetPath/$child", File(dest, child))
        }
    }
}
