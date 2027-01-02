package com.critical.vexaemulator.epic

import android.content.Context
import android.system.Os
import com.critical.vexaemulator.guest.GuestInstaller
import java.io.File
import java.security.MessageDigest
import java.util.UUID
import java.util.concurrent.TimeUnit
import java.util.zip.ZipInputStream
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject

/** A failure whose message is written for the user. */
class EpicException(message: String) : Exception(message)

/** Nonvisual store operations only. Games are always launched by GameActivity. */
object LegendaryBackend {
    /** A small Linux system for what VEXA itself needs: Python for Epic, keyboard data for the X server. */
    const val TOOLS = "tools"
    private const val PYTHON = "usr/bin/python3.11"
    private val gate = Mutex()
    @Volatile private var active: Process? = null
    @Volatile private var groupFile: File? = null

    fun config(context: Context) = File(context.noBackupFilesDir, "epic-auth")
    fun games(context: Context) = File(context.filesDir, "guests")

    fun rootfs(context: Context): File {
        val root = File(context.filesDir, TOOLS).canonicalFile
        if (!File(root, PYTHON).isFile) {
            throw EpicException("VEXA's Python is not on this phone. Connect it to the PC and build VEXA again.")
        }
        return root
    }

    @Synchronized
    fun install(context: Context, root: File = rootfs(context)): File {
        val metadata = JSONObject(context.assets.open("compat/legendary-runtime.json").bufferedReader().use { it.readText() })
        val hash = metadata.getString("sha256")
        val base = File(context.filesDir, "epic/backend").apply { mkdirs() }
        val target = File(base, hash)
        if (!File(target, ".complete").isFile) {
            val temporary = File(base, ".${UUID.randomUUID()}").apply { mkdirs() }
            val archive = File(temporary, "runtime.zip")
            try {
                context.assets.open("compat/legendary-runtime.zip").use { input -> archive.outputStream().use(input::copyTo) }
                val digest = MessageDigest.getInstance("SHA-256")
                archive.inputStream().use { input ->
                    val buffer = ByteArray(65536)
                    while (true) { val n = input.read(buffer); if (n < 0) break; digest.update(buffer, 0, n) }
                }
                require(digest.digest().joinToString("") { "%02x".format(it) } == hash) { "Epic backend package is damaged" }
                ZipInputStream(archive.inputStream()).use { zip ->
                    while (true) {
                        val entry = zip.nextEntry ?: break
                        val output = File(temporary, entry.name).canonicalFile
                        require(output.path.startsWith(temporary.canonicalPath + File.separator)) { "Invalid Epic backend archive" }
                        if (entry.isDirectory) output.mkdirs() else {
                            output.parentFile?.mkdirs()
                            output.outputStream().use { zip.copyTo(it) }
                        }
                    }
                }
                archive.delete()
                File(temporary, ".complete").writeText(hash)
                if (target.exists()) target.deleteRecursively()
                check(temporary.renameTo(target)) { "Could not install Epic backend" }
            } finally { temporary.deleteRecursively() }
        }
        for (name in listOf("epic_backend.py", "epic_network.py", "epic_cli.py", "rockstar_cef.py")) {
            val helper = File(root, "opt/vexa/$name")
            helper.parentFile?.mkdirs()
            val bytes = context.assets.open("compat/$name").use { it.readBytes() }
            if (!helper.isFile || !helper.readBytes().contentEquals(bytes)) {
                helper.writeBytes(bytes)
                helper.setReadable(true, false)
            }
        }
        config(context).mkdirs()
        Os.chmod(config(context).path, 448)
        return target
    }

    fun cancel() {
        val process = active ?: return
        if (!process.isAlive) return
        val group = runCatching { groupFile?.takeIf { it.isFile }?.readText()?.trim()?.toIntOrNull() }.getOrNull()
        if (group != null && group > 1) runCatching { Os.kill(-group, 15) }
        process.destroy()
    }

    suspend fun call(context: Context, action: String, fields: JSONObject = JSONObject()): JSONObject =
        gate.withLock { run(context, action, fields) }

    /**
     * Signs the game in and returns the environment that tells the runtime what to start. The one-time
     * code is only in the private file named there, which the runtime deletes as it reads it.
     */
    suspend fun prepareLaunch(context: Context, appName: String, data: File, environment: List<String>): List<String> {
        fun value(key: String) = environment.lastOrNull { it.startsWith("$key=") }?.substringAfter('=')
        val folder = File(context.noBackupFilesDir, "epic-launch")
        // A download holds the lock for as long as it takes.
        withTimeoutOrNull(20_000) { gate.lock(); true }
            ?: throw EpicException("Epic is still busy with a download. Wait for it or stop it, then start the game again.")
        try {
            folder.deleteRecursively()
            folder.mkdirs()
            Os.chmod(folder.path, 448)
            val file = File(folder, UUID.randomUUID().toString())
            val fields = JSONObject().put("appName", appName).put("data", data.path).put("launchFile", file.path)
                .put("offline", value("VEXA_EPIC_OFFLINE") == "1").put("parent", value("VEXA_EPIC_PARENT") == "1")
                .put("prerequisite", value("VEXA_EPIC_PREREQUISITE").orEmpty())
            try {
                run(context, "launch", fields)
            } catch (error: IllegalStateException) {
                throw error as? kotlinx.coroutines.CancellationException ?: EpicException(error.message ?: "Epic operation failed")
            }
            return environment.filterNot { it.startsWith("VEXA_EPIC_") } + "VEXA_EPIC_LAUNCH=${file.path}"
        } finally {
            gate.unlock()
        }
    }

    private suspend fun run(context: Context, action: String, fields: JSONObject): JSONObject =
        withContext(Dispatchers.IO) {
            currentCoroutineContext().ensureActive()
            val root = rootfs(context)
            val shared = File(root, "dev/shm").apply { mkdirs() }
            require(!java.nio.file.Files.isSymbolicLink(shared.toPath())) { "Epic shared memory directory must be private" }
            Os.chmod(shared.path, 448)
            GuestInstaller.ensureRuntime(context)
            val backend = install(context, root)
            val task = File(context.noBackupFilesDir, "epic-tasks/${UUID.randomUUID()}").apply { mkdirs() }
            Os.chmod(task.path, 448)
            val request = File(task, "request.json")
            val result = File(task, "result.json")
            val input = JSONObject(fields.toString()).put("action", action).put("gamesRoot", games(context).path)
            request.writeText(input.toString())
            Os.chmod(request.path, 384)
            val native = context.applicationInfo.nativeLibraryDir
            val loader = "$native/libvexaloader.so"
            val python = File(root, PYTHON)
            val builder = ProcessBuilder(loader, "--vexa-start", python.path,
                File(root, "opt/vexa/epic_backend.py").path, request.path, result.path)
                .directory(task).redirectOutput(File("/dev/null")).redirectError(File("/dev/null"))
            builder.environment().apply {
                remove("LD_PRELOAD")
                put("LD_LIBRARY_PATH", native)
                put("VEXA_REEXEC", loader)
                put("VEXA_ROOTFS", root.path)
                put("VEXA_THUNK_HOST", File(context.filesDir, "thunks/host").path)
                put("VEXA_THUNK_GUEST", File(context.filesDir, "thunks/guest").path)
                put("VEXA_WORKDIR", task.path)
                put("VEXA_ARTIFACTS", task.path)
                put("VEXA_COMPAT_SESSION", "epic-tool-${task.name}")
                put("PYTHONPATH", "$backend:${File(root, "opt/vexa")}")
                put("PYTHONDONTWRITEBYTECODE", "1")
                put("EPIC_DNS_BRIDGE", EpicDnsBridge.start())
                put("PYTHONHOME", "/usr")
                put("LEGENDARY_CONFIG_PATH", config(context).path)
                put("HOME", config(context).path)
                put("TMPDIR", File(root, "tmp").apply { mkdirs() }.path)
                put("PATH", "/usr/bin:/bin")
                put("VEXA_GUEST_LD_LIBRARY_PATH", "/usr/lib/x86_64-linux-gnu:/lib/x86_64-linux-gnu")
            }
            var process: Process? = null
            try {
                groupFile = File(task, "result.pid")
                process = builder.start()
                active = process
                val limit = System.nanoTime() + TimeUnit.SECONDS.toNanos(if (action in setOf("install", "repair")) 86400 else 180)
                while (!process.waitFor(200, TimeUnit.MILLISECONDS)) {
                    currentCoroutineContext().ensureActive()
                    check(System.nanoTime() < limit) { "Epic operation timed out. Check connection and retry." }
                }
                currentCoroutineContext().ensureActive()
                check(result.isFile) { "Epic backend could not start. Open logs for details." }
                val response = JSONObject(result.readText())
                check(response.optBoolean("ok")) { response.optString("message", "Epic operation failed") }
                response.getJSONObject("data")
            } finally {
                if (process?.isAlive == true) {
                    cancel()
                    process.waitFor(2, TimeUnit.SECONDS)
                    if (process.isAlive) process.destroyForcibly()
                }
                // Workers may outlive a terminated parent; the private group is scoped to this task.
                runCatching { groupFile?.takeIf { it.isFile }?.readText()?.trim()?.toIntOrNull() }.getOrNull()?.let { group ->
                    if (group > 1) runCatching { Os.kill(-group, 9) }
                }
                active = null
                groupFile = null
                task.deleteRecursively()
            }
        }
}
