package com.critical.vexaemulator.steam

import android.content.Context
import com.critical.vexaemulator.logging.LogCategory
import com.critical.vexaemulator.logging.LogLevel
import com.critical.vexaemulator.logging.VexaLogger
import com.critical.vexaemulator.steam.library.SteamLibrary
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.protobufs.steamclient.Enums.ECloudStoragePersistState
import `in`.dragonbra.javasteam.steam.handlers.steamcloud.FileUploadBlockDetails
import `in`.dragonbra.javasteam.steam.handlers.steamcloud.SteamCloud
import `in`.dragonbra.javasteam.types.KeyValue
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.future.await
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.Date
import java.util.zip.ZipInputStream

/** One game's place in Steam Cloud: its HOME and install folder. Remembered so its saves can be managed without launching it. */
data class CloudGame(val appId: Int, val home: File, val gameDir: File)

// Pulls an app's Steam Cloud files into the guest before it starts and sends
// changed ones back after it closed. Files with a root token
// (%LinuxXdgConfigHome%, %GameInstall%, ...) land where the game looks for them.
// Files without one are ISteamRemoteStorage files; the Steam API stub reads
// those from $HOME/.local/share/vexa/steam/<appid>/remote. The rules are in
// CloudSaves; replaced copies are kept under files/steam/cloud/<appid>/history.
object SteamCloudSync {
    private const val LIST_TIMEOUT_MS = 20_000L

    // A game started right after the last one closed must wait for its upload.
    private val mutex = Mutex()

    suspend fun pull(
        context: Context,
        game: CloudGame,
        onProgress: (String) -> Unit,
        onConflict: suspend (List<CloudConflict>) -> Map<String, CloudChoice>,
    ): CloudSyncResult {
        remember(context, game)
        if (mutex.isLocked) onProgress("finishing the last upload")
        return guarded("Steam Cloud sync", "using local saves") {
            sync(context, game, refreshRules = true) { it.pull(onProgress, onConflict) }
        }
    }

    suspend fun push(context: Context, game: CloudGame, replace: Set<String> = emptySet()): CloudSyncResult =
        guarded("Steam Cloud upload", "saves are only on this device") { sync(context, game) { it.push(replace) } }

    suspend fun entries(context: Context, game: CloudGame): List<CloudEntry> =
        sync(context, game, rulesOptional = true) { it.entries() }

    suspend fun useCloud(context: Context, game: CloudGame, name: String) = sync(context, game) { it.useCloud(name) }

    suspend fun restore(context: Context, game: CloudGame, name: String, version: SaveVersion) =
        sync(context, game) { it.restore(name, version) }

    /** Null until the game was started once; only then is its save folder known. */
    fun knownGame(context: Context, appId: Int): CloudGame? = runCatching {
        val json = JSONObject(File(store(context, appId), "location.json").readText())
        CloudGame(appId, File(json.getString("home")), File(json.getString("gameDir"))).takeIf { it.gameDir.isDirectory }
    }.getOrNull()

    private fun remember(context: Context, game: CloudGame) {
        runCatching {
            File(store(context, game.appId), "location.json").writeText(
                JSONObject().put("home", game.home.path).put("gameDir", game.gameDir.path).toString())
        }
    }

    private fun store(context: Context, appId: Int) = File(context.filesDir, "steam/cloud/$appId").apply { mkdirs() }

    private suspend fun guarded(what: String, otherwise: String, block: suspend () -> CloudSyncResult): CloudSyncResult = try {
        block().also { VexaLogger.log(LogLevel.INFO, LogCategory.BOOT, "$what finished", mapOf("result" to it.summary())) }
    } catch (error: TimeoutCancellationException) {
        VexaLogger.log(LogLevel.WARN, LogCategory.BOOT, "$what timed out")
        CloudSyncResult(skipped = "cloud timed out, $otherwise")
    } catch (error: CancellationException) {
        throw error
    } catch (error: Throwable) {
        warn("$what failed", error)
        CloudSyncResult(skipped = if (error is CloudOffline) "offline, $otherwise" else "cloud unavailable, $otherwise")
    }

    /**
     * Where the game keeps its saves, from Steam's app info. The last answer is kept
     * for when Steam cannot be asked. With neither, syncing would mean guessing.
     */
    private suspend fun rules(store: File, appId: Int, refresh: Boolean, optional: Boolean): SaveRules {
        val cache = File(store, "ufs.vdf")
        val kept = if (cache.isFile) runCatching { KeyValue.loadFromString(cache.readText()) }.getOrNull() else null
        if (kept != null && !refresh) return SaveRules.parse(kept)
        val fresh = try {
            withTimeout(LIST_TIMEOUT_MS) { SteamLibrary.cloudSettings(appId) }
        } catch (error: Throwable) {
            if (error is CancellationException && error !is TimeoutCancellationException) throw error
            warn("Save folders of $appId could not be read from Steam", error)
            return when {
                kept != null -> SaveRules.parse(kept)
                optional -> SaveRules.NONE
                else -> throw IOException("save folders unknown", error)
            }
        }
        runCatching { fresh.saveToFile(cache, false) }.onFailure { warn("Save folders were not kept", it) }
        return SaveRules.parse(fresh)
    }

    private suspend fun <T> sync(
        context: Context,
        game: CloudGame,
        refreshRules: Boolean = false,
        rulesOptional: Boolean = false,
        block: suspend (CloudSaves) -> T,
    ): T = mutex.withLock {
        withContext(Dispatchers.IO) {
            val store = store(context, game.appId)
            val manifestFile = File(store, "manifest.json")
            val manifest = readManifest(manifestFile)
            val rules = rules(store, game.appId, refreshRules, rulesOptional)
            val steamId = SteamSessionStore.load(context)?.steamId?.toLongOrNull() ?: 0L
            try {
                block(CloudSaves(
                    SteamCloudApi(game.appId), SaveLocations(game.home, game.gameDir, game.appId, rules, steamId),
                    SaveHistory(File(store, "history"), File(store, "backup"), System::currentTimeMillis),
                    manifest, System::currentTimeMillis, rules, ::warn,
                ))
            } finally {
                writeManifest(manifestFile, manifest)
            }
        }
    }

    private fun warn(message: String, error: Throwable) = VexaLogger.log(
        LogLevel.WARN, LogCategory.BOOT, message, mapOf("error" to "${error.javaClass.simpleName}: ${error.message}"))

    private class CloudOffline : IOException("not signed in to Steam")

    private class SteamCloudApi(private val appId: Int) : CloudApi {
        private val cloud: SteamCloud get() = SteamLink.cloud() ?: throw CloudOffline()

        override suspend fun list(): List<RemoteSave> {
            val list = retry("list") { withTimeout(LIST_TIMEOUT_MS) { cloud.getAppFileListChange(appId, 0).await() } }
            return list.files.filter { it.rawFileSize >= 0 }.map { info ->
                val prefix = list.pathPrefixes.getOrNull(info.pathPrefixIndex).orEmpty()
                RemoteSave(
                    name = prefix + info.filename, sha = info.shaFile.toHex(), time = info.timestamp.time,
                    size = info.rawFileSize.toLong(), platforms = info.platformsToSync,
                    deleted = info.persistState == ECloudStoragePersistState.k_ECloudStoragePersistStateDeleted,
                )
            }
        }

        override suspend fun download(save: RemoteSave): ByteArray =
            fetch(save.name).also { check(sha1(it) == save.sha) { "the cloud copy changed meanwhile" } }

        override suspend fun upload(files: List<CloudUpload>) {
            val batch = withTimeout(LIST_TIMEOUT_MS) {
                cloud.beginAppUploadBatch(
                    appId = appId, machineName = "VEXA", filesToUpload = files.map { it.name },
                    filesToDelete = emptyList(), clientId = 0L, appBuildId = 0L,
                ).await()
            }
            check(batch.batchID != 0L) { "Steam did not open an upload" }
            var ok = false
            try {
                files.forEach { send(it, batch.batchID) }
                ok = true
            } finally {
                // An open batch blocks the game's cloud on every other computer.
                withContext(NonCancellable) {
                    runCatching {
                        withTimeout(LIST_TIMEOUT_MS) {
                            cloud.completeAppUploadBatch(appId, batch.batchID, if (ok) EResult.OK else EResult.Fail).await()
                        }
                    }.onFailure { warn("Steam Cloud batch was not closed", it) }
                }
            }
        }

        private suspend fun send(file: CloudUpload, batch: Long) {
            val client = SteamLink.connectedClient() ?: throw CloudOffline()
            val sha = file.sha.chunked(2).map { it.toInt(16).toByte() }.toByteArray()
            val plan = withTimeout(LIST_TIMEOUT_MS) {
                cloud.beginFileUpload(
                    appId = appId, fileSize = file.bytes.size, rawFileSize = file.bytes.size, fileSha = sha,
                    timestamp = Date(file.time), filename = file.name, platformsToSync = file.platforms,
                    cellId = client.cellID ?: 0, canEncrypt = false, uploadBatchId = batch,
                ).await()
            }
            // No blocks: Steam already holds this content.
            if (plan.blockRequests.isEmpty()) return
            check(!plan.encryptFile) { "Steam asked for an encrypted upload" }
            var sent = false
            try {
                plan.blockRequests.forEach { block -> retry("upload ${file.name}") { put(block, file.bytes) } }
                sent = true
            } finally {
                withContext(NonCancellable) {
                    val committed = withTimeout(LIST_TIMEOUT_MS) { cloud.commitFileUpload(sent, appId, sha, file.name).await() }
                    if (sent) check(committed) { "Steam did not accept ${file.name}" }
                }
            }
        }

        private fun put(block: FileUploadBlockDetails, bytes: ByteArray) {
            val body = block.explicitBodyData.takeIf { it.isNotEmpty() }
                ?: bytes.copyOfRange(block.blockOffset.toInt(), block.blockOffset.toInt() + block.blockLength)
            val scheme = if (block.useHttps) "https" else "http"
            val connection = URL("$scheme://${block.urlHost}${block.urlPath}").openConnection() as HttpURLConnection
            try {
                connection.connectTimeout = 10_000
                connection.readTimeout = 30_000
                connection.requestMethod = if (block.httpMethod == HTTP_POST) "POST" else "PUT"
                connection.doOutput = true
                connection.setRequestProperty("Content-Type", "application/octet-stream")
                // The connection works these two out itself; sending them twice breaks the request.
                block.requestHeaders.filterNot { it.name.equals("Content-Length", true) || it.name.equals("Host", true) }
                    .forEach { connection.setRequestProperty(it.name, it.value) }
                connection.setFixedLengthStreamingMode(body.size)
                connection.outputStream.use { it.write(body) }
                check(connection.responseCode in 200..299) { "HTTP ${connection.responseCode}" }
            } finally {
                connection.disconnect()
            }
        }

        private suspend fun fetch(name: String): ByteArray {
            val meta = retry("download-url $name", attempts = 1) {
                withTimeout(LIST_TIMEOUT_MS) { cloud.clientFileDownload(appId, name).await() }
            }
            check(meta.urlHost.isNotBlank()) { "no download URL" }
            check(!meta.encrypted) { "encrypted payload" }
            val scheme = if (meta.useHttps) "https" else "http"
            val connection = URL("$scheme://${meta.urlHost}${meta.urlPath}").openConnection() as HttpURLConnection
            connection.connectTimeout = 5_000
            connection.readTimeout = 10_000
            meta.requestHeaders.forEach { connection.setRequestProperty(it.name, it.value) }
            val raw = try {
                check(connection.responseCode == 200) { "HTTP ${connection.responseCode}" }
                connection.inputStream.use { it.readBytes() }
            } finally {
                connection.disconnect()
            }
            val bytes = if (raw.size >= 4 && raw[0] == 'P'.code.toByte() && raw[1] == 'K'.code.toByte() &&
                raw[2].toInt() == 3 && raw[3].toInt() == 4 && raw.size != meta.rawFileSize
            ) {
                ZipInputStream(ByteArrayInputStream(raw)).use { zip ->
                    checkNotNull(zip.nextEntry) { "empty archive" }
                    zip.readBytes()
                }
            } else {
                raw
            }
            val expected = meta.shaFile.toHex()
            check(expected.isEmpty() || sha1(bytes) == expected) { "checksum mismatch" }
            return bytes
        }

        private companion object { const val HTTP_POST = 3 }
    }

    private suspend fun <T> retry(stage: String, attempts: Int = 3, block: suspend () -> T): T {
        var last: Throwable? = null
        repeat(attempts) { attempt ->
            try {
                return block()
            } catch (error: TimeoutCancellationException) {
                last = IOException("Steam did not answer")
            } catch (error: CancellationException) {
                throw error
            } catch (error: CloudOffline) {
                throw error
            } catch (error: Throwable) {
                last = error
                VexaLogger.log(
                    LogLevel.WARN, LogCategory.BOOT, "Steam Cloud $stage attempt ${attempt + 1} failed",
                    mapOf("error" to "${error.javaClass.simpleName}: ${error.message} ${error.cause?.message.orEmpty()}"),
                )
                kotlinx.coroutines.delay(1_500L * (attempt + 1))
            }
        }
        throw last ?: IllegalStateException(stage)
    }

    private fun readManifest(file: File): MutableMap<String, String> {
        val map = mutableMapOf<String, String>()
        runCatching {
            val files = JSONObject(file.readText()).getJSONObject("files")
            files.keys().forEach { map[it] = files.getString(it) }
        }
        return map
    }

    private fun writeManifest(file: File, manifest: Map<String, String>) {
        runCatching {
            file.writeText(JSONObject().put("files", JSONObject(manifest)).toString())
        }
    }

    private fun ByteArray?.toHex(): String = this?.joinToString("") { "%02x".format(it) }.orEmpty()
}
