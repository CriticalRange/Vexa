package com.critical.vexaemulator.steam.library
import android.content.Context
import android.system.Os
import `in`.dragonbra.javasteam.enums.EDepotFileFlag
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.steam.cdn.Client
import `in`.dragonbra.javasteam.steam.cdn.Server
import `in`.dragonbra.javasteam.steam.handlers.steamapps.SteamApps
import `in`.dragonbra.javasteam.steam.handlers.steamcontent.SteamContent
import `in`.dragonbra.javasteam.steam.steamclient.SteamClient
import `in`.dragonbra.javasteam.types.KeyValue
import `in`.dragonbra.javasteam.util.SteamKitWebRequestException
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.future.await
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import com.critical.vexaemulator.runtime.GuestExecutableFormat
import com.critical.vexaemulator.steam.SteamConnectionLost
import com.critical.vexaemulator.steam.isConnectionLoss
import com.critical.vexaemulator.runtime.GuestExecutableFormats
import java.io.File
import java.io.RandomAccessFile
import java.nio.file.Files
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong

enum class SteamBuild(val os: String, val title: String) {
    Linux("linux", "Linux"),
    Windows("windows", "Windows"),
    ;

    val menuLabel: String get() = "$title Build"
}

data class SteamDepot(
    val depotId: Int,
    val ownerAppId: Int,
    val manifestGid: Long,
    /** True when the depot names this OS. Shared depots leave it false and still need a license. */
    val osSpecific: Boolean,
)
data class DepotProgress(
    val fraction: Float,
    val label: String,
    val receivedBytes: Long = 0,
    val totalBytes: Long = 0,
    val bytesPerSecond: Long = 0,
    val paused: Boolean = false,
)
internal class DownloadControl {
    @Volatile var isCancelled: Boolean = false
        private set
    fun cancel() { isCancelled = true }
    /** Bytes really downloaded, across reconnects; chunks reused from disk do not count. */
    val fetchedBytes = AtomicLong()
    private val paused = MutableStateFlow(false)
    val isPaused: Boolean get() = paused.value
    fun toggle(): Boolean {
        paused.value = !paused.value
        return paused.value
    }
    suspend fun awaitRunning() { paused.first { !it } }
}

internal class DownloadProgressTracker(private val total: Long, private val report: (DepotProgress) -> Unit) {
    private var completed = 0L
    private var networkBytes = 0L
    private var sampleBytes = 0L
    private var sampleTime = System.nanoTime()
    private var speed = 0L

    @Synchronized fun addCompleted(bytes: Long) { completed += bytes }
    @Synchronized fun addNetwork(bytes: Long) { networkBytes += bytes }
    @Synchronized fun publish(paused: Boolean) {
        val now = System.nanoTime()
        val elapsed = (now - sampleTime) / 1_000_000_000.0
        if (elapsed >= 1.0 || paused) {
            speed = if (paused || elapsed <= 0.0) 0 else ((networkBytes - sampleBytes) / elapsed).toLong()
            sampleBytes = networkBytes
            sampleTime = now
        }
        report(DepotProgress(
            fraction = if (total == 0L) 0f else (completed.toDouble() / total).toFloat().coerceIn(0f, 1f),
            label = if (paused) "Paused" else "Downloading",
            receivedBytes = completed,
            totalBytes = total,
            bytesPerSecond = if (paused) 0 else speed,
            paused = paused,
        ))
    }
}
    private const val parallelFetches = 24

// Mirrors GameNative's JavaSteam path: depot key, manifest request code, CDN manifest, chunks.
// GameNative then hands bytes to libgndownload. VEXA writes the chunks itself and does not load that library.
object SteamDepotDownloader {
    fun linuxDepots(app: KeyValue, appId: Int): List<SteamDepot> = depotsFor(app, appId, SteamBuild.Linux)

    fun windowsDepots(app: KeyValue, appId: Int): List<SteamDepot> = depotsFor(app, appId, SteamBuild.Windows)

    fun depotsFor(app: KeyValue, appId: Int, build: SteamBuild): List<SteamDepot> {
        val depots = app["depots"]
        if (depots === KeyValue.INVALID || depots.children.isEmpty()) return emptyList()
        val os = build.os
        val supports = listsOs(app["common"]["oslist"], os) ||
            launchExecutable(app, os) != null ||
            depots.children.any { listsOs(it["config"]["oslist"], os) }
        if (!supports) return emptyList()
        return depots.children.mapNotNull { child ->
            val depotId = child.name?.toIntOrNull() ?: return@mapNotNull null
            val systems = osNames(child["config"]["oslist"])
            // An empty OS list is shared game data and is needed by both builds.
            if (systems.isNotEmpty() && os !in systems) return@mapNotNull null
            if (child["dlcappid"].asInteger(0) > 0) return@mapNotNull null
            val arch = child["config"]["osarch"].asString().orEmpty().trim()
            if (arch.isNotEmpty() && arch != "64" && arch != "32") return@mapNotNull null
            val language = child["config"]["language"].asString().orEmpty().trim()
            if (language.isNotEmpty() && !language.equals("english", ignoreCase = true)) return@mapNotNull null
            val gidText = child["manifests"]["public"]["gid"].asString().orEmpty().trim()
            val gid = gidText.toULongOrNull()?.toLong() ?: return@mapNotNull null
            val owner = child["depotfromapp"].asInteger(appId).takeIf { it > 0 } ?: appId
            SteamDepot(depotId, owner, gid, osSpecific = os in systems)
        }
    }

    private fun launchEntry(app: KeyValue, os: String): KeyValue? {
        val entries = app["config"]["launch"].children.filter {
            !it["executable"].asString().isNullOrBlank()
        }
        return entries.firstOrNull { listsOs(it["config"]["oslist"], os) }
            // An untagged launch entry can describe the Windows launcher. Only
            // use it when the app itself declares Windows support; never infer
            // a Linux launcher from an untagged Windows executable.
            ?: entries.firstOrNull {
                os == "windows" && listsOs(app["common"]["oslist"], os) &&
                    osNames(it["config"]["oslist"]).isEmpty()
            }
    }

    fun launchExecutable(app: KeyValue, os: String = "linux"): String? {
        val chosen = launchEntry(app, os) ?: return null
        val executable = chosen["executable"].asString().orEmpty().trim()
        return executable.takeIf { it.isNotEmpty() }
    }

    private fun osNames(value: KeyValue): List<String> =
        value.asString().orEmpty().split(',').map { it.trim().lowercase() }.filter { it.isNotEmpty() }

    private fun listsOs(value: KeyValue, os: String): Boolean = os.lowercase() in osNames(value)

    internal fun downloadDepots(
        candidates: List<SteamDepot>,
        allowedDepots: Set<Int>,
        build: SteamBuild,
    ): List<SteamDepot> {
        // Some games list multiple Windows builds, only one of which belongs to
        // the account's package. Do not request keys for unrelated builds.
        if (candidates.any { it.osSpecific && it.depotId in allowedDepots }) {
            return candidates.filter { it.depotId in allowedDepots }
        }
        // Some packages omit the platform depot despite granting its key.
        // Keep the existing fallback when no platform-specific entitlement is known.
        return candidates.filter { it.osSpecific || it.depotId in allowedDepots }
    }

    internal fun parseLaunchArguments(command: String): List<String> {
        val result = mutableListOf<String>()
        var index = 0
        while (index < command.length) {
            while (index < command.length && command[index].isWhitespace()) index++
            if (index == command.length) break
            val arg = StringBuilder()
            var quoted = false
            while (index < command.length && (quoted || !command[index].isWhitespace())) {
                var slashes = 0
                while (index < command.length && command[index] == '\\') { slashes++; index++ }
                if (index < command.length && command[index] == '"') {
                    repeat(slashes / 2) { arg.append('\\') }
                    if (slashes % 2 == 1) arg.append('"') else quoted = !quoted
                    index++
                } else {
                    repeat(slashes) { arg.append('\\') }
                    if (index < command.length && (quoted || !command[index].isWhitespace())) arg.append(command[index++])
                }
            }
            require(!quoted) { "Unterminated quote in Steam launch arguments" }
            result.add(arg.toString())
        }
        return result
    }

    internal suspend fun download(
        context: Context,
        client: SteamClient,
        appId: Int,
        title: String,
        app: KeyValue,
        allowedDepots: Set<Int>,
        build: SteamBuild = SteamBuild.Linux,
        control: DownloadControl = DownloadControl(),
        onProgress: (DepotProgress) -> Unit,
    ): InstalledSteamProgram = coroutineScope {
        val depots = downloadDepots(depotsFor(app, appId, build), allowedDepots, build)
        if (depots.isEmpty()) {
            error("No ${build.title} depot is included in this account's licenses")
        }
        val guestId = InstalledSteamPrograms.variantId(appId, build)
        val relativePath = "guests/$guestId"
        val root = File(context.filesDir, relativePath)
        root.mkdirs()
        val apps = client.getHandler(SteamApps::class.java) ?: error("Steam apps handler missing")
        val content = client.getHandler(SteamContent::class.java) ?: error("Steam content handler missing")
        onProgress(DepotProgress(-1f, "Finding download servers..."))
        val servers = withTimeout(20_000) { content.getServersForSteamPipe(client.cellID, 32, this@coroutineScope).await() }
            .filter { !it.steamChinaOnly && !it.host.isNullOrBlank() && !it.useAsProxy &&
                (it.type == "SteamCache" || it.type == "CDN") &&
                (it.allowedAppIds.isEmpty() || appId in it.allowedAppIds) }
            .sortedWith(compareBy<Server> { if (it.protocol == Server.ConnectionProtocol.HTTPS) 0 else 1 }.thenBy { it.weightedLoad })
        if (servers.isEmpty()) error("Steam returned no content servers")
        android.util.Log.i("VexaSteamLibrary", "CDN cell=${client.cellID} servers=" +
            servers.joinToString { "${it.host}:${it.port} cell=${it.cellId} load=${it.weightedLoad}" })
        // JavaSteam's shared client opens at most five requests per host, over one HTTP/2
        // connection. Separate HTTP/1.1 connections are what fills a fast line.
        val transport = client.configuration.httpClient.newBuilder()
            .dispatcher(okhttp3.Dispatcher().apply { maxRequests = parallelFetches; maxRequestsPerHost = parallelFetches })
            .connectionPool(okhttp3.ConnectionPool(parallelFetches, 30, java.util.concurrent.TimeUnit.SECONDS))
            .protocols(listOf(okhttp3.Protocol.HTTP_1_1))
            .build()
        val cdn = Client(SteamClient(`in`.dragonbra.javasteam.steam.steamclient.configuration.SteamConfiguration.create {
            it.withHttpClient(transport)
        }))
        val tokens = TokenCache(servers)
        try {
            // Steam's own client keeps two dozen chunk fetches in flight.
            val chunkGate = Semaphore(parallelFetches)
            // Each chunk in work holds up to three 1 MiB buffers, so this bounds the memory.
            val workGate = Semaphore(parallelFetches + 8)
            val fileGate = Semaphore(8)
            var totalBytes = 0L
            val manifests = depots.map { depot ->
                control.awaitRunning()
                onProgress(DepotProgress(-1f, "Authorizing game files..."))
                val keyCallback = withTimeout(15_000) { apps.getDepotDecryptionKey(depot.depotId, depot.ownerAppId).toFuture().await() }
                if (keyCallback.result != EResult.OK || keyCallback.depotKey.isEmpty()) {
                    error("Depot ${depot.depotId} key: ${keyCallback.result}")
                }
                val requestCode = withTimeout(15_000) { content.getManifestRequestCode(
                    depot.depotId,
                    depot.ownerAppId,
                    depot.manifestGid,
                    "public",
                    null,
                    this,
                ).await() }
                onProgress(DepotProgress(-1f, "Reading download manifest..."))
                val manifest = downloadManifest(cdn, depot, requestCode, keyCallback.depotKey, servers, content, depot.ownerAppId, this, tokens)
                if (manifest.filenamesEncrypted && !manifest.decryptFilenames(keyCallback.depotKey)) {
                    error("Depot ${depot.depotId} filenames did not decrypt")
                }
                totalBytes += manifest.files.sumOf { file -> file.chunks.sumOf { it.uncompressedLength.toLong() } }
                Triple(depot, manifest, keyCallback.depotKey)
            }
            val tracker = DownloadProgressTracker(totalBytes, onProgress)
            tracker.publish(control.isPaused)
            val progressJob = launch {
                while (true) {
                    delay(1000)
                    tracker.publish(control.isPaused)
                }
            }
            try {
            manifests.forEach { (depot, manifest, key) ->
                // No batch barrier: files start as workers free up, so a slow
                // file no longer stalls the next group of small files.
                coroutineScope { manifest.files.map { file -> async {
                    fileGate.withPermit {
                    control.awaitRunning()
                    val relative = file.fileName.orEmpty().replace('\\', '/')
                    if (relative.isBlank()) return@async
                    val dest = childFile(root, relative)
                    if (file.flags.contains(EDepotFileFlag.Directory)) {
                        dest.mkdirs()
                        return@async
                    }
                    if (file.flags.contains(EDepotFileFlag.Symlink)) {
                        dest.parentFile?.mkdirs()
                        val target = file.linkTarget.orEmpty()
                        require(target.isNotBlank()) { "Depot symlink has no target: $relative" }
                        val linkDestination = File(dest.parentFile, target).canonicalPath
                        require(!File(target).isAbsolute && linkDestination.startsWith(root.canonicalPath + File.separator)) { "Depot symlink is outside the guest folder" }
                        // exists() follows symlinks and misses dangling links on a
                        // resumed download. Unlink the entry itself; only absence
                        // is harmless. A failed link must not mark the depot complete.
                        Files.deleteIfExists(dest.toPath())
                        Os.symlink(target, dest.absolutePath)
                        return@async
                    }
                    dest.parentFile?.mkdirs()
                    RandomAccessFile(dest, "rw").use { output ->
                        val next = AtomicInteger(0)
                        coroutineScope {
                            // Many games are one huge archive, so a single file must be able to use every slot.
                            List(minOf(parallelFetches + 8, file.chunks.size)) {
                                async {
                                  while (true) {
                                    control.awaitRunning()
                                    val index = next.getAndIncrement()
                                    if (index >= file.chunks.size) break
                                    workGate.withPermit {
                                    val chunk = file.chunks[index]
                                    require(chunk.compressedLength in 1..(32 * 1024 * 1024)) { "Unexpected compressed chunk size" }
                                    val size = chunk.uncompressedLength
                                    if (size <= 0 || size > 32 * 1024 * 1024) error("Unexpected chunk size $size")
                                    val existing = ByteArray(size)
                                    val reusable = synchronized(output) {
                                        if (output.length() < chunk.offset + size) false else {
                                            output.seek(chunk.offset)
                                            output.readFully(existing)
                                            chunkMatches(existing, chunk.checksum)
                                        }
                                    }
                                    if (reusable) {
                                        tracker.addCompleted(size.toLong())
                                        return@withPermit
                                    }
                                    // The permit covers the HTTP fetch only; decrypt/decompress is
                                    // CPU work and must not hold a network slot.
                                    val encrypted = ByteArray(chunk.compressedLength)
                                    val fetched = chunkGate.withPermit {
                                        control.awaitRunning()
                                        downloadChunk(
                                            cdn, depot.depotId, chunk, encrypted, servers, content, depot.ownerAppId, this, tokens, index,
                                        )
                                    }
                                    if (!fetched) throw SteamConnectionLost("Could not download a chunk of $relative; check the connection and retry")
                                    tracker.addNetwork(encrypted.size.toLong())
                                    control.fetchedBytes.addAndGet(encrypted.size.toLong())
                                    control.awaitRunning()
                                    val buffer = ByteArray(size)
                                    val written = `in`.dragonbra.javasteam.steam.cdn.DepotChunk.process(chunk, encrypted, buffer, key)
                                    if (written != size) error("Incomplete chunk in $relative")
                                    synchronized(output) {
                                        output.seek(chunk.offset)
                                        output.write(buffer, 0, written)
                                    }
                                    tracker.addCompleted(written.toLong())
                                    }
                                  }
                                }
                            }.awaitAll()
                        }
                        if (output.length() != file.totalSize) output.setLength(file.totalSize)
                    }
                    dest.setReadable(true, false)
                    if (file.flags.contains(EDepotFileFlag.Executable)) dest.setExecutable(true, false)
                    }
                } }.awaitAll() }
            }
            } finally {
                progressJob.cancel()
            }
        } finally {
            // close() also shuts down the dispatcher and pool, which belong to this download only.
            runCatching { cdn.close() }
        }
        val preferred = launchExecutable(app, build.os)
        val launch = launchEntry(app, build.os)
        val fileName = resolveExecutable(root, preferred, build)
            ?: error(
                if (build == SteamBuild.Windows) {
                    "Windows depot downloaded, but no Windows executable was found"
                } else {
                    "Linux depot downloaded, but no x86 or x86_64 executable was found"
                },
            )
        File(root, fileName).setExecutable(true, false)
        val installed = InstalledSteamProgram(
            id = guestId,
            title = title,
            appId = appId,
            relativePath = relativePath,
            fileName = fileName,
            args = if (build == SteamBuild.Windows && preferred?.replace('\\', '/') == fileName)
                parseLaunchArguments(launch?.get("arguments")?.asString().orEmpty()) else emptyList(),
            workingDirectory = if (build == SteamBuild.Windows && preferred?.replace('\\', '/') == fileName)
                launch?.get("workingdir")?.asString().orEmpty() else "",
            os = build.os,
        )
        InstalledSteamPrograms.upsert(context, installed)
        onProgress(DepotProgress(1f, "Installed"))
        installed
    }
    /** Debug benchmark replays owned depot chunks in memory; never modifies game files. */
    internal suspend fun benchmark(client: SteamClient, app: KeyValue, appId: Int, report: (String) -> Unit) = coroutineScope {
        val depot = depotsFor(app, appId, SteamBuild.Windows).first { it.osSpecific }
        val apps = client.getHandler(SteamApps::class.java)!!
        val content = client.getHandler(SteamContent::class.java)!!
        val available = withTimeout(20_000) { content.getServersForSteamPipe(client.cellID, 32, this@coroutineScope).await() }
            .filter { !it.steamChinaOnly && (it.type == "CDN" || it.type == "SteamCache") &&
                (it.allowedAppIds.isEmpty() || appId in it.allowedAppIds) && !it.useAsProxy }
            .sortedBy { if (it.protocol == Server.ConnectionProtocol.HTTPS) 0 else 1 }
        val key = withTimeout(15000) { apps.getDepotDecryptionKey(depot.depotId, depot.ownerAppId).toFuture().await() }.depotKey
        val code = withTimeout(15000) { content.getManifestRequestCode(depot.depotId, depot.ownerAppId, depot.manifestGid, "public", null, this).await() }
        val tokens = TokenCache(available)
        val manifest = downloadManifest(Client(client), depot, code, key, available, content, appId, this, tokens)
        if (manifest.filenamesEncrypted) check(manifest.decryptFilenames(key))
        val chunks = manifest.files.maxBy { it.totalSize }.chunks.filter { it.compressedLength > 100000 }.take(96)
        check(chunks.isNotEmpty())
        report("cell=${client.cellID} chunks=${chunks.size} compressedMiB=${chunks.sumOf { it.compressedLength.toLong() } / 1048576.0}")
        suspend fun measure(server: Server, workers: Int, perHost: Int, decode: Boolean): Double {
            val dispatcher = okhttp3.Dispatcher().apply { maxRequests = 64; maxRequestsPerHost = perHost }
            val http = client.configuration.httpClient.newBuilder().dispatcher(dispatcher)
                .connectionPool(okhttp3.ConnectionPool()).build()
            val config = `in`.dragonbra.javasteam.steam.steamclient.configuration.SteamConfiguration.create { it.withHttpClient(http) }
            val cdn = Client(SteamClient(config))
            val next = AtomicInteger(0)
            val started = System.nanoTime()
            val cpu = java.util.concurrent.atomic.AtomicLong(0)
            var failed = false
            try {
                val token = tokens.get(content, depot.depotId, appId, server, this@coroutineScope)
                withTimeout(60000) {
                    coroutineScope { List(workers) { async {
                        while (true) {
                            val n = next.getAndIncrement(); if (n >= chunks.size) break
                            val c = chunks[n]; val bytes = ByteArray(c.compressedLength)
                            cdn.downloadDepotChunk(depot.depotId, c, server, bytes, null, null, token)
                            if (decode) {
                                val before = android.os.Debug.threadCpuTimeNanos()
                                val output = ByteArray(c.uncompressedLength)
                                check(`in`.dragonbra.javasteam.steam.cdn.DepotChunk.process(c, bytes, output, key) == output.size)
                                check(chunkMatches(output, c.checksum))
                                cpu.addAndGet(android.os.Debug.threadCpuTimeNanos() - before)
                            }
                        }
                    } }.awaitAll() }
                }
            } catch (error: Exception) {
                if (error is CancellationException && error !is kotlinx.coroutines.TimeoutCancellationException) throw error
                failed = true
                report("host=${server.host} workers=$workers perHost=$perHost decode=$decode failed=${error.javaClass.simpleName}")
            } finally { cdn.close() } // This transport belongs exclusively to this case.
            val seconds = (System.nanoTime() - started) / 1e9
            val mbps = if (failed) 0.0 else chunks.sumOf { it.compressedLength.toLong() } * 8 / seconds / 1000000
            if (!failed) report("host=${server.host} workers=$workers perHost=$perHost decode=$decode seconds=%.3f Mbps=%.1f cpuMs=%.1f".format(java.util.Locale.US, seconds, mbps, cpu.get()/1e6))
            return mbps
        }
        var best = available.first(); var speed = -1.0
        for (server in available.take(3)) {
            val measured = measure(server, 6, 5, false)
            if (measured > speed) { speed = measured; best = server }
        }
        for (workers in listOf(6, 16, 32)) {
            measure(best, workers, workers, false)
            measure(best, workers, workers, true)
        }
    }

    private suspend fun downloadManifest(
        cdn: Client,
        depot: SteamDepot,
        requestCode: Long,
        depotKey: ByteArray,
        servers: List<Server>,
        content: SteamContent,
        appId: Int,
        scope: CoroutineScope,
        tokens: TokenCache,
    ): `in`.dragonbra.javasteam.types.DepotManifest {
        val failures = linkedMapOf<String, Int>()
        for (server in servers) {
            for (attempt in 0..1) {
                try {
                    val manifest = withTimeoutOrNull(20_000) {
                        val token = tokens.get(content, depot.depotId, appId, server, scope)
                        cdn.downloadManifest(depot.depotId, depot.manifestGid, requestCode.toULong(),
                            server, depotKey, null, token)
                    }
                    if (manifest != null) return manifest
                    failures.merge("timeout", 1, Int::plus)
                } catch (error: Exception) {
                    currentCoroutineContext().ensureActive()
                    val status = (error as? SteamKitWebRequestException)?.statusCode ?: 0
                    val label = if (status > 0) "HTTP $status" else error.javaClass.simpleName
                    failures.merge(label, 1, Int::plus)
                    android.util.Log.w("VexaSteamLibrary", "Manifest depot ${depot.depotId}: $label")
                    if (attempt == 0 && (status == 401 || status == 403)) {
                        tokens.invalidate(depot.depotId, appId, server)
                    } else if (status in 400..499) {
                        break
                    }
                }
            }
        }
        val summary = failures.entries.joinToString(", ") { "${it.key}: ${it.value}" }
        val message = "Depot ${depot.depotId} manifest download failed ($summary)"
        // No HTTP answer from any server means the network is gone; otherwise Steam refused.
        if (failures.keys.none { it.startsWith("HTTP") }) throw SteamConnectionLost(message)
        error(message)
    }
    private suspend fun downloadChunk(
        cdn: Client,
        depotId: Int,
        chunk: `in`.dragonbra.javasteam.types.ChunkData,
        destination: ByteArray,
        servers: List<Server>,
        content: SteamContent,
        appId: Int,
        scope: CoroutineScope,
        tokens: TokenCache,
        chunkIndex: Int,
    ): Boolean {
        // Like DepotDownloader, reuse a healthy CDN and move only on failure.
        // A broken host is retired for all workers, not retried for every chunk.
        for (attempt in servers.indices) {
            val server = tokens.servers.take()
            val started = System.nanoTime()
            var settled = false
            try {
                val fetched = try { withTimeoutOrNull(20_000) {
                    val token = tokens.get(content, depotId, appId, server, scope)
                    val received = cdn.downloadDepotChunk(depotId, chunk, server, destination, null, null, token)
                    received == destination.size
                } == true } catch (error: Exception) {
                    currentCoroutineContext().ensureActive()
                    val status = (error as? SteamKitWebRequestException)?.statusCode ?: 0
                    if (status == 401 || status == 403) tokens.invalidate(depotId, appId, server)
                    android.util.Log.w("VexaSteamLibrary", "Chunk depot $depotId host=${server.host}: ${if (status > 0) "HTTP $status" else error.javaClass.simpleName}")
                    false
                }
                settled = true
                if (fetched) {
                    tokens.servers.done(server, destination.size, System.nanoTime() - started)
                    return true
                }
                tokens.servers.failed(server)
            } finally {
                if (!settled) tokens.servers.release(server)
            }
            android.util.Log.w("VexaSteamLibrary", "Chunk depot $depotId attempt ${attempt + 1}/${servers.size} failed or timed out")
        }
        return false
    }
    private class TokenCache(available: List<Server>) {
        val servers = CdnServerPool(available)
        private data class Entry(val value: String?, val expires: Long)
        private val entries = ConcurrentHashMap<String, Entry>()
        private val locks = ConcurrentHashMap<String, Mutex>()
        fun invalidate(depotId: Int, appId: Int, server: Server) {
            val host = server.host?.takeIf { it.isNotBlank() } ?: server.vHost ?: return
            entries.remove("$appId/$depotId/$host")
        }
        suspend fun get(content: SteamContent, depotId: Int, appId: Int, server: Server, scope: CoroutineScope): String? {
            val host = server.host?.takeIf { it.isNotBlank() } ?: server.vHost ?: return null
            val key = "$appId/$depotId/$host"
            return locks.getOrPut(key) { Mutex() }.withLock {
                val now = System.currentTimeMillis()
                entries[key]?.takeIf { it.expires > now }?.let { return@withLock it.value }
                // Files come over plain HTTPS. Losing the Steam session must not stop them, so ask
                // the server without a token; one that needs it answers 401 and the download resumes.
                val response = try {
                    withTimeoutOrNull(8000) { content.getCDNAuthToken(appId, depotId, host, this).await() }
                } catch (error: Exception) {
                    currentCoroutineContext().ensureActive()
                    if (!isConnectionLoss(error)) throw error
                    null
                }
                val value = response?.token?.takeIf { response.result == EResult.OK && it.isNotBlank() }
                // Public servers need no token. Cache that answer too instead of issuing an RPC per chunk.
                val expires = if (value != null) response.expiration.time - 30_000 else now + 30_000
                if (value != null || response?.result == EResult.OK) entries[key] = Entry(value, expires)
                value
            }
        }
    }
    internal fun chunkMatches(data: ByteArray, checksum: Int): Boolean =
        `in`.dragonbra.javasteam.util.Adler32.calculate(data) == checksum

    private fun childFile(root: File, relative: String): File {
        val parts = relative.split('/').filter { it.isNotEmpty() && it != "." }
        if (parts.isEmpty() || parts.any { it == ".." }) error("Depot path is outside the guest folder")
        val dest = parts.fold(root) { parent, part -> File(parent, part) }
        val rootPath = root.canonicalPath
        val destPath = dest.canonicalPath
        if (destPath != rootPath && !destPath.startsWith(rootPath + File.separator)) {
            error("Depot path is outside the guest folder")
        }
        return dest
    }
    internal fun resolveExecutable(root: File, preferred: String?, build: SteamBuild): String? {
        if (!preferred.isNullOrBlank()) {
            val relative = preferred.replace('\\', '/')
            val file = runCatching { childFile(root, relative) }.getOrNull()
            if (file != null && file.isFile && executableRank(file, build) != null) return relative
            if (build == SteamBuild.Windows) {
                error("Steam's configured Windows launcher is missing or unsupported: $preferred. Verify the downloaded files; another executable cannot replace its launch arguments and setup.")
            }
        }
        val scriptName = preferred?.replace('\\', '/')?.substringAfterLast('/')
            ?.takeIf { it.endsWith(".sh", ignoreCase = true) }?.substringBefore('.')
        return root.walkTopDown()
            .maxDepth(6)
            .filter { it.isFile && isLaunchCandidate(it.name) }
            .mapNotNull { file -> executableRank(file, build)?.let { file to it } }
            .minWithOrNull(
                compareBy<Pair<File, Int>> { it.second }
                    // "deadcells.sh" is a script around the binary "deadcells" next to it.
                    .thenBy { scriptName == null || !it.first.name.substringBefore('.').equals(scriptName, ignoreCase = true) }
                    .thenByDescending { it.first.length() }
            )
            ?.first
            ?.relativeTo(root)
            ?.path
            ?.replace('\\', '/')
    }

    /** False for libraries, also versioned ones such as libSDL2-2.0.so.0. */
    internal fun isLaunchCandidate(name: String): Boolean {
        val lower = name.lowercase()
        return !lower.endsWith(".so") && ".so." !in lower && !lower.endsWith(".hdll") && !lower.endsWith(".dll") &&
            "crashhandler" !in lower && !lower.startsWith("unins")
    }

    /** Lower is better: 64-bit before 32-bit. Null means this file cannot launch the build. */
    private fun executableRank(file: File, build: SteamBuild): Int? = when (build) {
        SteamBuild.Linux -> when (elfMachine(file)) {
            62 -> 0
            3 -> 1
            else -> null
        }
        SteamBuild.Windows -> when (GuestExecutableFormats.detect(file)) {
            GuestExecutableFormat.PE -> peBitnessRank(file)
            else -> null
        }
    }

    internal fun peBitnessRank(file: File): Int = runCatching {
        RandomAccessFile(file, "r").use { input ->
            require(input.length() >= 64)
            input.seek(60)
            val offset = Integer.toUnsignedLong(Integer.reverseBytes(input.readInt()))
            require(offset >= 64 && offset <= input.length() - 6)
            input.seek(offset + 4)
            val machine = input.readUnsignedByte() or (input.readUnsignedByte() shl 8)
            if (machine == 0x8664) 0 else 1
        }
    }.getOrDefault(1)
    /** x86_64 is 62, i386 is 3. Half-Life's Linux build is the 32-bit one. */
    private fun elfMachine(file: File): Int? {
        val header = ByteArray(20)
        val ok = runCatching {
            file.inputStream().use { input -> input.read(header) == header.size }
        }.getOrDefault(false)
        if (!ok || header[0] != 0x7f.toByte() || header[1] != 'E'.code.toByte() ||
            header[2] != 'L'.code.toByte() || header[3] != 'F'.code.toByte()
        ) return null
        val machine = (header[18].toInt() and 0xff) or ((header[19].toInt() and 0xff) shl 8)
        val clazz = header[4].toInt()
        return when {
            clazz == 2 && machine == 62 -> 62
            clazz == 1 && machine == 3 -> 3
            else -> null
        }
    }
}
