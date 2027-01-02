package com.critical.vexaemulator.steam

import android.content.Context
import android.net.ConnectivityManager
import android.os.Process
import com.critical.vexaemulator.guest.GuestProgram
import com.critical.vexaemulator.logging.LogCategory
import com.critical.vexaemulator.logging.LogLevel
import com.critical.vexaemulator.logging.VexaLogger
import com.critical.vexaemulator.runtime.GuestExecutableFormats
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import java.io.File
import java.io.RandomAccessFile
import java.net.Inet4Address
import java.nio.file.Files
import java.nio.file.LinkOption

/** Says in plain words why a game that needs Steam cannot start. The message is shown to the user. */
class SteamClientException(message: String) : Exception(message)

/**
 * Valve's own ARM64 Linux Steam client, run beside a Windows game that insists on one.
 *
 * It draws on the game's X server, so that has to be up first, and the game has to wait until the
 * client is signed in: RunProtonVexa waits for the file this object leaves in the shared folder.
 * steam_loader.c and steam_compat.c make the client run on Android. The game's side is Valve's library
 * for Android from the same client; Wine's lsteamclient loads it, and it reaches the client over TCP.
 */
object SteamClientHost {
    private const val LOADER = "libvexasteamld.so"
    private const val INTERFACE_ID_BASE = 76561197960265728L
    private val loggedOn =
        Regex("""\[Logged On, [^]]*] \[U:1:(\d+)] RecvMsgClientLogOnResponse\(\) : processing complete""")

    private fun folder(context: Context) = File(context.filesDir, "steam-arm64")
    private fun home(context: Context) = File(folder(context), "home")
    // Short on purpose: socket paths may have 107 characters.
    private fun shared(context: Context) = File(context.filesDir, "sipc")

    fun isInstalled(context: Context) = File(folder(context), "steamrtarm64/steam").isFile

    /**
     * Windows games of Steam run with its client, as on a PC: some quit without it, and the file does not
     * tell which. The switch on the game's page overrules. Empty for other games: isNeeded decides.
     */
    fun choice(program: GuestProgram, chosen: Boolean?): List<String> = when {
        program.env.any { it.startsWith("VEXA_EPIC_APP=") } -> emptyList()
        chosen != null -> listOf("VEXA_STEAM_CLIENT=${if (chosen) 1 else 0}")
        SteamGameIdentity.appId(program) != null -> listOf("VEXA_STEAM_CLIENT=1")
        else -> emptyList()
    }

    /** Steam's own protection refuses to start without a client. VEXA_STEAM_CLIENT=1 or 0 overrules. */
    fun isNeeded(executable: File, environment: List<String>): Boolean =
        when (environment.lastOrNull { it.startsWith("VEXA_STEAM_CLIENT=") }?.substringAfter('=')) {
            "1" -> true
            "0" -> false
            else -> GuestExecutableFormats.hasSection(executable, ".bind")
        }

    /** Clears the last run and returns what the game needs to find the client. Runs before the game's processes exist. */
    fun prepare(context: Context, environment: List<String>): List<String> {
        if (!isInstalled(context)) {
            throw SteamClientException("This game needs the Steam client, which is not on this phone yet. Run the VEXA install again with the phone connected.")
        }
        if (SteamSessionStore.load(context) == null) {
            throw SteamClientException("This game needs Steam. Sign in to Steam in VEXA first, then start it again.")
        }
        stop(context)
        val client = folder(context)
        val shared = shared(context)
        File(shared, "shm").deleteRecursively()
        for (name in listOf("shm", "tmp")) File(shared, name).mkdirs()
        for (name in listOf("ready", "failed", "door")) File(shared, name).delete()
        link(File(shared, "tmp/.X11-unix"), File(context.filesDir, "${com.critical.vexaemulator.epic.LegendaryBackend.TOOLS}/tmp/.X11-unix"))
        File(client, ".cef-enable-remote-debugging").createNewFile()
        val steam = File(home(context), ".steam").apply { mkdirs() }
        for ((name, target) in mapOf("root" to "", "steam" to "", "sdk32" to "linux32", "sdk64" to "linux64", "sdkarm64" to "linuxarm64")) {
            link(File(steam, name), if (target.isEmpty()) client else File(client, target))
        }
        return gameEnvironment(environment, shared.path, client.path)
    }

    /** What a game expects of an installed Steam: its Windows files in the prefix, the client's state in the home folder. */
    fun furnish(context: Context, prefix: File, home: File) {
        val client = folder(context)
        val steam = File(prefix, "drive_c/Program Files (x86)/Steam").apply { mkdirs() }
        val files = mapOf(
            "steam.exe" to "legacycompat/SteamService.exe", "Steam.dll" to "legacycompat/Steam.dll",
            "steamclient.dll" to "steamclient.dll", "steamclient64.dll" to "steamclient64.dll",
            "GameOverlayRenderer64.dll" to "GameOverlayRenderer64.dll",
        )
        for ((name, source) in files) link(File(steam, name), File(client, source))
        val state = File(home, ".steam").apply { mkdirs() }
        for (name in listOf("steam.pid", "steam.token", "steam.pipe", "registry.vdf", "root", "steam")) {
            link(File(state, name), File(home(context), ".steam/$name"))
        }
    }

    internal fun gameEnvironment(environment: List<String>, shared: String, client: String): List<String> {
        val own = listOf(
            "VEXA_STEAM_IPC=$shared",
            "STEAM_COMPAT_CLIENT_INSTALL_PATH=$client",
            "WINE_ANDROID_STEAMCLIENT=$client/androidarm64/libsteamclient.so",
        )
        val keys = own.map { it.substringBefore('=') }.toSet()
        return environment.filterNot { it.substringBefore('=') in keys } + own
    }

    fun isUsedBy(environment: List<String>) = environment.any { it.startsWith("VEXA_STEAM_IPC=") }

    /** Starts the client and returns once it is signed in. The X server has to be running. */
    suspend fun start(context: Context) = withContext(Dispatchers.IO) {
        try {
            val began = System.currentTimeMillis()
            launchAndSignIn(context)
            File(shared(context), "ready").createNewFile()
            VexaLogger.log(
                LogLevel.INFO, LogCategory.BOOT, "Steam client ready",
                mapOf("seconds" to "%.1f".format((System.currentTimeMillis() - began) / 1000.0)),
            )
        } catch (error: Throwable) {
            File(shared(context), "failed").createNewFile()
            throw error
        }
    }

    private suspend fun launchAndSignIn(context: Context) {
        val session = SteamSessionStore.load(context)
            ?: throw SteamClientException("Sign in to Steam in VEXA first, then start the game again.")
        val account = session.steamId.toLongOrNull()?.minus(INTERFACE_ID_BASE)
        val client = folder(context)
        val connection = File(client, "logs/connection_log.txt")
        val seen = connection.length()
        val process = launch(context)
        // The client signs in by itself when it remembers this account.
        val remembered = runCatching { File(client, "config/loginusers.vdf").readText().contains("\"${session.steamId}\"") }.getOrDefault(false)
        val start = System.nanoTime()
        fun seconds() = (System.nanoTime() - start) / 1_000_000_000
        var nextTry = if (remembered) 20L else 0L
        var refused: Int? = null
        while (seconds() < 75) {
            delay(250)
            val signedIn = account(since(connection, seen))
            if (signedIn != null && (account == null || signedIn == account)) return
            if (!process.isAlive) throw SteamClientException("The Steam client stopped while starting. Open logs for details.")
            if (seconds() < nextTry || !File(shared(context), "door").exists()) continue
            val result = try {
                SteamClientLogin.signIn(context)
            } catch (_: Exception) {
                continue // Its interface is still loading. The error is not logged: it may quote the answer.
            }
            val before = refused
            refused = result.takeIf { it != 1 }
            VexaLogger.log(LogLevel.INFO, LogCategory.BOOT, "Steam client sign-in", mapOf("result" to result.toString()))
            if (refused != null && before != null) break
            nextTry = seconds() + if (refused != null) 5 else 15
        }
        throw SteamClientException(
            if (refused != null) "Steam did not accept the saved sign-in (code $refused). Sign out of Steam in VEXA and sign in again."
            else "Steam could not sign in. Check the internet connection and try again. Some games also run with \"Steam client\" switched off on the game's page.",
        )
    }

    internal fun account(log: String): Long? = loggedOn.findAll(log).lastOrNull()?.groupValues?.get(1)?.toLongOrNull()

    private fun since(file: File, offset: Long): String = runCatching {
        RandomAccessFile(file, "r").use { input ->
            // The client starts a new file when this one is full.
            input.seek(if (input.length() < offset) 0 else offset)
            ByteArray((input.length() - input.filePointer).coerceAtMost(1_000_000).toInt()).also(input::readFully).toString(Charsets.UTF_8)
        }
    }.getOrDefault("")

    private fun launch(context: Context): java.lang.Process {
        val client = folder(context)
        val runtime = File(client, "rt")
        val libraries = File(runtime, "lib/aarch64-linux-gnu")
        val native = context.applicationInfo.nativeLibraryDir
        val program = File(client, "steamrtarm64/steam").path
        val builder = ProcessBuilder(
            "$native/$LOADER", program, "-inhibitbootstrap", "-noverifyfiles", "-nocrashdialog",
            "-cef-disable-gpu", "-cef-disable-sandbox", "-silent",
        ).directory(client).redirectErrorStream(true)
            .redirectOutput(File(client, "logs").apply { mkdirs() }.resolve("vexa-client.log"))
            .redirectInput(File("/dev/null"))
        builder.environment().apply {
            clear()
            put("DISPLAY", ":0")
            put("LANG", "C")
            put("PATH", "${runtime.path}/bin:/system/bin")
            put("HOME", home(context).path)
            for (name in listOf("TMPDIR", "XDG_RUNTIME_DIR")) put(name, File(shared(context), "tmp").path)
            put("LD_LIBRARY_PATH", "$client/steamrtarm64:$libraries:$libraries/pulseaudio")
            put("LD_PRELOAD", "$native/libvexasteamcompat.so")
            put("VEXA_STEAM_IPC", shared(context).path)
            put("VEXA_STEAM_USR", runtime.path)
            put("VEXA_STEAM_LOADER", "$native/$LOADER")
            put("VEXA_STEAM_GLIBC", "$libraries/ld-2.31.so")
            put("VEXA_STEAM_EXE", program)
            put("VEXA_STEAM_TRACE", "1")
            put("VEXA_DNS", nameServers(context))
            put("STEAM_RUNTIME", "0")
            put("STEAM_ZENITY", "/system/bin/true")
            put("SSL_CERT_DIR", "${runtime.path}/etc/ssl/certs")
            put("FONTCONFIG_FILE", "${runtime.path}/etc/fonts/fonts.conf")
            put("XKB_CONFIG_ROOT", "${runtime.path}/share/X11/xkb")
        }
        return builder.start()
    }

    private fun nameServers(context: Context): String {
        val manager = context.getSystemService(ConnectivityManager::class.java)
        val servers = manager.getLinkProperties(manager.activeNetwork)?.dnsServers.orEmpty().filterIsInstance<Inet4Address>()
        return servers.mapNotNull { it.hostAddress }.ifEmpty { listOf("8.8.8.8") }.joinToString(",")
    }

    /** Ends the client and everything it started; they all run through the same loader. */
    fun stop(context: Context) {
        val loader = "${context.applicationInfo.nativeLibraryDir}/$LOADER"
        for (signal in listOf(15, Process.SIGNAL_KILL, Process.SIGNAL_KILL)) {
            val running = processes(loader)
            if (running.isEmpty()) return
            running.forEach { Process.sendSignal(it, signal) }
            for (i in 0 until 15) if (processes(loader).isNotEmpty()) Thread.sleep(100) else return
        }
    }

    private fun processes(loader: String): List<Int> = File("/proc").list().orEmpty().mapNotNull { it.toIntOrNull() }.filter { pid ->
        pid != Process.myPid() &&
            runCatching { Files.readSymbolicLink(File("/proc/$pid/exe").toPath()).toString() }.getOrNull() == loader
    }

    /** Signing out of Steam in VEXA signs this client out too. */
    fun forget(context: Context) {
        if (!folder(context).isDirectory) return
        stop(context)
        for (name in listOf("local.vdf", "config/loginusers.vdf", "config/config.vdf", "home/.steam/registry.vdf")) File(folder(context), name).delete()
    }

    private fun link(at: File, to: File) {
        val path = at.toPath()
        if (Files.isSymbolicLink(path) && Files.readSymbolicLink(path) == to.toPath()) return
        if (Files.exists(path, LinkOption.NOFOLLOW_LINKS)) if (Files.isSymbolicLink(path)) Files.delete(path) else at.deleteRecursively()
        Files.createSymbolicLink(path, to.toPath())
    }
}
