package com.critical.vexaemulator.steam

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import java.io.File
import java.net.URLDecoder
import java.net.URLEncoder
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.security.MessageDigest

enum class CloudChoice { Local, Remote }

/** One save that changed on this device and in Steam Cloud since they last agreed. */
data class CloudConflict(
    val name: String,
    val localMtime: Long,
    val remoteTime: Long,
    val localSize: Long = 0,
    val remoteSize: Long = 0,
)

data class RemoteSave(
    val name: String,
    val sha: String,
    val time: Long,
    val size: Long,
    val deleted: Boolean = false,
    val platforms: Int = -1,
)

class CloudUpload(val name: String, val bytes: ByteArray, val sha: String, val time: Long, val platforms: Int)

/** The Steam side, so the rules below can be tested without an account. */
interface CloudApi {
    suspend fun list(): List<RemoteSave>
    suspend fun download(save: RemoteSave): ByteArray

    /** Sends the files. The caller lists the cloud again to learn what really arrived. */
    suspend fun upload(files: List<CloudUpload>)
}

enum class CloudState { Synced, OnlyCloud, OnlyDevice, DeviceNewer, CloudNewer, Conflict }

/**
 * [base] is the hash both sides last agreed on. Without one nothing tells which
 * side is ahead, so two different files are a conflict and never decided by date.
 */
fun cloudState(local: String?, remote: String?, base: String?): CloudState = when {
    remote == null -> CloudState.OnlyDevice
    local == null -> CloudState.OnlyCloud
    local == remote -> CloudState.Synced
    base == remote -> CloudState.DeviceNewer
    base == local -> CloudState.CloudNewer
    else -> CloudState.Conflict
}

data class CloudSyncResult(
    val downloaded: Int = 0,
    val uploaded: Int = 0,
    val upToDate: Int = 0,
    val keptLocal: Int = 0,
    val unmapped: Int = 0,
    val conflicts: Int = 0,
    val failed: Int = 0,
    val skipped: String? = null,
) {
    fun summary(): String = skipped ?: buildList {
        if (downloaded > 0) add("$downloaded downloaded")
        if (uploaded > 0) add("$uploaded uploaded")
        if (upToDate > 0) add("$upToDate current")
        if (keptLocal > 0) add("$keptLocal newer on device")
        if (unmapped > 0) add("$unmapped unmapped")
        if (conflicts > 0) add("$conflicts need a choice")
        if (failed > 0) add("$failed failed")
    }.joinToString(", ").ifEmpty { "nothing to sync" }
}

data class SaveVersion(val file: File, val savedAt: Long, val time: Long, val size: Long, val fromCloud: Boolean)

data class CloudEntry(
    val name: String,
    /** Null while Steam cannot be asked. */
    val state: CloudState?,
    val localTime: Long?,
    val localSize: Long?,
    val cloudTime: Long?,
    val cloudSize: Long?,
    val versions: List<SaveVersion>,
)

/** Earlier copies of each save, from either side. A save is never replaced without one. */
class SaveHistory(private val dir: File, private val legacyDir: File, private val now: () -> Long) {
    private fun folder(name: String) = File(dir, URLEncoder.encode(name, "UTF-8"))

    fun names(): List<String> = dir.list().orEmpty().map { URLDecoder.decode(it, "UTF-8") }

    fun has(name: String, sha: String): Boolean = files(name).any { it.name.endsWith("_$sha") }

    fun add(name: String, bytes: ByteArray, time: Long, fromCloud: Boolean, savedAt: Long = now()) {
        val sha = sha1(bytes)
        if (bytes.isEmpty() || has(name, sha)) return
        val target = File(folder(name).apply { mkdirs() }, "${savedAt}_${if (fromCloud) "cloud" else "device"}_$sha")
        val temp = File(target.parentFile, "tmp")
        temp.writeBytes(bytes)
        temp.setLastModified(time)
        moveOver(temp, target)
        versions(name).drop(KEEP).forEach { it.file.delete() }
    }

    fun versions(name: String): List<SaveVersion> = files(name).mapNotNull { file ->
        val parts = file.name.split('_')
        val savedAt = parts.first().toLongOrNull() ?: return@mapNotNull null
        SaveVersion(file, savedAt, file.lastModified(), file.length(), parts[1] == "cloud")
    }.sortedByDescending { it.savedAt }

    /** Older builds kept a single copy per file here. It stays in place and is listed too. */
    fun importLegacy(name: String) {
        val old = File(legacyDir, name.replace(Regex("[^A-Za-z0-9._-]"), "_")).takeIf { it.isFile } ?: return
        runCatching { add(name, old.readBytes(), old.lastModified(), fromCloud = false, savedAt = old.lastModified()) }
    }

    private fun files(name: String): List<File> =
        folder(name).listFiles().orEmpty().filter { it.isFile && it.name.count { c -> c == '_' } == 2 }

    private companion object { const val KEEP = 10 }
}

/** Where a cloud name lives in the guest. [gameDir] is the install folder, [steamId] the 64-bit account id. */
class SaveLocations(
    home: File,
    private val gameDir: File,
    private val appId: Int,
    private val rules: SaveRules = SaveRules.NONE,
    private val steamId: Long = 0,
) {
    private val remote = File(home, ".local/share/vexa/steam/$appId/remote")
    private val installSave = File(gameDir, "save")
    private val token = Regex("^%(\\w+)%(.*)$")
    private val roots = mapOf(
        "gameinstall" to gameDir,
        "linuxhome" to home,
        "linuxxdgdatahome" to File(home, ".local/share"),
        "linuxxdgconfighome" to File(home, ".config"),
        "steamclouddocuments" to remote,
    )
    // Used when Steam names no Linux folder for it. This is where Unity keeps such saves.
    private val unity = File(home, ".config/unity3d")

    /**
     * Dead Cells reads and writes save/ in its install folder and never looks at the
     * RemoteStorage copy, so cloud files have to land there as well. Steam's app info
     * does not mention it.
     */
    private val usesInstallSave = appId == DEAD_CELLS

    fun resolve(name: String): File? {
        val match = token.matchEntire(placeTruckProfiles(name)) ?: return inside(remote, name)
        val root = match.groupValues[1]
        val path = withAccount(cleanPath(match.groupValues[2]))
        // The rule's own spelling of the folder wins: Linux tells upper and lower case apart.
        val folder = rules.rules.filter { it.root.equals(root, true) }.map { withAccount(it.path) }
            .filter { it.isEmpty() || path.startsWith("$it/", ignoreCase = true) }.maxByOrNull { it.length }
        if (folder == null) return locate(root, path)
        return locate(root, folder, path.substring(folder.length).trimStart('/'))
    }

    private fun locate(root: String, folder: String, rest: String = ""): File? {
        val override = rules.overrides.firstOrNull { it.root.equals(root, true) }
        val base = roots[(override?.useInstead ?: root).lowercase()]
            ?: unity.takeIf { override == null && root.equals("WinAppDataLocalLow", true) } ?: return null
        return inside(base, joinPath(withAccount(override?.localPath(folder) ?: folder), rest))
    }

    private fun withAccount(path: String): String = if (steamId == 0L) path else path
        .replace("{64BitSteamID}", steamId.toString(), ignoreCase = true)
        .replace("{Steam3AccountID}", (steamId and 0xffffffffL).toString(), ignoreCase = true)

    /** The install copy, when the game has one. It wins over the RemoteStorage copy. */
    fun installCopy(name: String): File? {
        if (name.startsWith("%") || name.contains('\\')) return null
        return inside(installSave, name)?.takeIf { usesInstallSave || it.isFile }
    }

    fun visible(name: String): File? = installCopy(name) ?: resolve(name)

    /** Names for the saves the game made itself, whether or not the cloud has them. */
    fun localNames(): List<String> {
        val stored = remote.walkTopDown().filter { it.isFile && ".vexa-" !in it.name }
            .map { it.relativeTo(remote).invariantSeparatorsPath }.toList()
        val installed = if (!usesInstallSave) emptyList() else
            installSave.list().orEmpty().filter { DEAD_CELLS_SAVE.matches(it) }
        return (stored + installed + rules.rules.flatMap(::matching)).distinct()
    }

    private fun matching(rule: SaveRule): List<String> {
        val path = withAccount(rule.path)
        // An account folder that cannot be told yet must not match somebody else's.
        if ('{' in path) return emptyList()
        val folder = locate(rule.root, path)?.takeIf { it.isDirectory } ?: return emptyList()
        val byPath = '/' in rule.pattern
        val depth = if (rule.recursive) 16 else rule.pattern.count { it == '/' } + 1
        val pattern = glob(rule.pattern)
        val found = folder.walkTopDown().maxDepth(depth).filter { file ->
            file.isFile && ".vexa-" !in file.name &&
                pattern.matches(if (byPath) file.relativeTo(folder).invariantSeparatorsPath else file.name)
        }.toList()
        val siblings = found.flatMap { file -> rule.siblings.map { File(file.parentFile, "${file.nameWithoutExtension}.$it") } }
            .filter { it.isFile }
        val root = if (rule.root.equals("gameinstall", true)) "GameInstall" else rule.root
        return (found + siblings).map { "%$root%" + joinPath(path, it.relativeTo(folder).invariantSeparatorsPath) }
    }

    private fun glob(pattern: String): Regex = Regex(
        (if (pattern == "*.*") "*" else pattern).map {
            when (it) { '*' -> ".*"; '?' -> "."; else -> Regex.escape(it.toString()) }
        }.joinToString(""), RegexOption.IGNORE_CASE)

    // ETS2 and ATS publish Documents-relative "profiles/..." with no root token.
    // The game reads those from its XDG directory, not from the RemoteStorage stub.
    private fun placeTruckProfiles(name: String): String {
        if (name.startsWith("%")) return name
        val folder = when (appId) {
            227300 -> "Euro Truck Simulator 2"
            270880 -> "American Truck Simulator"
            else -> return name
        }
        if (!name.startsWith("profiles/") && !name.startsWith("steam_profiles/")) return name
        return "%LinuxXdgDataHome%/$folder/$name"
    }

    private fun inside(base: File, relative: String): File? {
        val root = base.canonicalFile
        val file = File(root, relative).canonicalFile
        return file.takeIf { it.path.startsWith(root.path + File.separator) }
    }

    private companion object {
        const val DEAD_CELLS = 588650
        val DEAD_CELLS_SAVE = Regex("user_\\w+\\.dat|customGameData_\\w+\\.json|dc_options\\.json")
    }
}

/**
 * Keeps an app's saves and its Steam Cloud files in step.
 *
 * Whatever gets replaced, here or in the cloud, is copied to [history] first. A
 * file both sides changed is only settled by the player. [base] holds the hash
 * both sides last agreed on and is written back by the caller.
 */
class CloudSaves(
    private val api: CloudApi,
    private val places: SaveLocations,
    private val history: SaveHistory,
    private val base: MutableMap<String, String>,
    private val now: () -> Long,
    private val limits: SaveRules = SaveRules.NONE,
    private val warn: (String, Throwable) -> Unit = { _, _ -> },
) {
    // The agreed hash belongs to one physical file. When a save turns out to live
    // somewhere else, nothing was agreed on for that file, whatever older notes say.
    private fun baseKey(name: String) = "$name|${places.visible(name)?.path}"

    private fun localSha(name: String): String? =
        places.visible(name)?.takeIf { it.isFile }?.let { sha1(it.readBytes()) }

    private fun stateOf(save: RemoteSave): CloudState = cloudState(localSha(save.name), save.sha, base[baseKey(save.name)])

    private fun agree(name: String, sha: String) { base[baseKey(name)] = sha }

    /** Before the game starts: fetch what is newer in the cloud, ask about real conflicts. */
    suspend fun pull(
        onProgress: (String) -> Unit,
        choose: suspend (List<CloudConflict>) -> Map<String, CloudChoice>,
    ): CloudSyncResult {
        onProgress("listing cloud files")
        val listed = api.list().filterNot { it.deleted }
        val saves = listed.filter { places.resolve(it.name) != null }
        val conflicts = saves.filter { stateOf(it) == CloudState.Conflict }.map {
            val file = checkNotNull(places.visible(it.name))
            CloudConflict(it.name, file.lastModified(), it.time, file.length(), it.size)
        }
        val choices = if (conflicts.isEmpty()) emptyMap() else choose(conflicts)
        var result = CloudSyncResult(unmapped = listed.size - saves.size)
        val wanted = mutableListOf<RemoteSave>()
        for (save in saves) {
            val state = stateOf(save)
            if (state == CloudState.Synced) {
                agree(save.name, save.sha)
                result = result.copy(upToDate = result.upToDate + 1)
            } else if (state == CloudState.OnlyCloud || state == CloudState.CloudNewer ||
                (state == CloudState.Conflict && choices[save.name] == CloudChoice.Remote)) {
                wanted += save
            } else {
                // The player saw the cloud copy and kept this one: it is ahead of it now.
                if (choices[save.name] == CloudChoice.Local) agree(save.name, save.sha)
                result = result.copy(keptLocal = result.keptLocal + 1)
            }
        }
        // Each file costs Steam two answers, so a few are fetched side by side. They are written one by one.
        for (group in wanted.chunked(PARALLEL)) {
            onProgress("${result.downloaded + 1}/${wanted.size} · ${group.first().name.substringAfterLast('/')}")
            val fetched = coroutineScope {
                group.map { save ->
                    async {
                        try {
                            Result.success(contentOf(save))
                        } catch (error: CancellationException) {
                            throw error
                        } catch (error: Throwable) {
                            Result.failure(error)
                        }
                    }
                }.awaitAll()
            }
            group.zip(fetched).forEach { (save, content) ->
                content.mapCatching { write(save.name, it, save.time); agree(save.name, save.sha) }
                    .onSuccess { result = result.copy(downloaded = result.downloaded + 1) }
                    .onFailure {
                        warn("Steam Cloud download failed: ${save.name}", it)
                        result = result.copy(failed = result.failed + 1)
                    }
            }
            // A failed transport usually fails the rest too. Let the game start.
            if (result.failed > 0) break
        }
        return result
    }

    /** After the game closed: send what changed here. [replace] also settles conflicts for those names. */
    suspend fun push(replace: Set<String> = emptySet()): CloudSyncResult {
        val listed = api.list()
        val remote = listed.associateBy { it.name }
        val names = replace.ifEmpty { remote.keys + newNames(remote.keys) }
        var count = listed.count { !it.deleted }
        var total = listed.filterNot { it.deleted }.sumOf { it.size }
        var result = CloudSyncResult()
        val uploads = mutableListOf<CloudUpload>()
        for (name in names) {
            val file = places.visible(name)?.takeIf { it.isFile } ?: continue
            val save = remote[name]
            // Deleted from another computer. Only an explicit upload brings it back.
            if (save?.deleted == true && name !in replace) continue
            val bytes = file.readBytes()
            val sha = sha1(bytes)
            val state = cloudState(sha, save?.takeIf { !it.deleted }?.sha, base[baseKey(name)])
            when {
                state == CloudState.Synced -> {
                    agree(name, sha)
                    result = result.copy(upToDate = result.upToDate + 1)
                }
                state == CloudState.CloudNewer && name !in replace -> Unit
                state == CloudState.Conflict && name !in replace -> result = result.copy(conflicts = result.conflicts + 1)
                // An empty or huge file is a broken save, not something to replace a good one with.
                bytes.isEmpty() || bytes.size > MAX_UPLOAD -> result = result.copy(failed = result.failed + 1)
                // Steam refuses files beyond the limits the game was given.
                save == null && limits.maxFiles > 0 && count >= limits.maxFiles ||
                    save == null && limits.maxBytes > 0 && total + bytes.size > limits.maxBytes ->
                    result = result.copy(failed = result.failed + 1)
                else -> try {
                    if (save == null) { count++; total += bytes.size }
                    if (save != null && !save.deleted && !history.has(name, save.sha))
                        history.add(name, api.download(save), save.time, fromCloud = true)
                    uploads += CloudUpload(name, bytes, sha, file.lastModified(), save?.platforms ?: -1)
                } catch (error: CancellationException) {
                    throw error
                } catch (error: Throwable) {
                    warn("Kept the cloud copy of $name, it could not be backed up", error)
                    result = result.copy(failed = result.failed + 1)
                }
            }
        }
        if (uploads.isEmpty()) return result
        try {
            api.upload(uploads)
        } catch (error: CancellationException) {
            throw error
        } catch (error: Throwable) {
            warn("Steam Cloud upload failed", error)
        }
        // Believe the listing, not the upload calls.
        val after = api.list().filterNot { it.deleted }.associate { it.name to it.sha }
        val arrived = uploads.filter { after[it.name] == it.sha }
        arrived.forEach { agree(it.name, it.sha) }
        return result.copy(uploaded = arrived.size, failed = result.failed + uploads.size - arrived.size)
    }

    // One file can be spelled in two ways. The cloud's spelling wins over ours.
    private fun newNames(known: Set<String>): List<String> {
        val taken = known.mapNotNull { places.visible(it)?.path }.toMutableSet()
        return places.localNames().filter { name -> name !in known && places.visible(name)?.path?.let(taken::add) == true }
    }

    /** Everything there is to choose from. Works without the cloud, then with states unknown. */
    suspend fun entries(): List<CloudEntry> {
        val listed = try {
            api.list()
        } catch (error: CancellationException) {
            throw error
        } catch (error: Throwable) {
            warn("Steam Cloud listing failed", error)
            null
        }
        val remote = listed?.filterNot { it.deleted }.orEmpty().associateBy { it.name }
        val known = remote.keys + history.names()
        return (known + newNames(known)).distinct().mapNotNull { name ->
            val file = places.visible(name) ?: return@mapNotNull null
            history.importLegacy(name)
            val save = remote[name]
            val local = file.takeIf { it.isFile }
            CloudEntry(
                name = name,
                state = if (listed == null || (local == null && save == null)) null
                else cloudState(localSha(name), save?.sha, base[baseKey(name)]),
                localTime = local?.lastModified(), localSize = local?.length(),
                cloudTime = save?.time, cloudSize = save?.size,
                versions = history.versions(name),
            )
        }.sortedByDescending { maxOf(it.localTime ?: 0, it.cloudTime ?: 0) }
    }

    suspend fun useCloud(name: String) =
        useCloud(checkNotNull(api.list().firstOrNull { it.name == name && !it.deleted }) { "not in Steam Cloud any more" })

    /** The RemoteStorage folder may hold this very version already. */
    private suspend fun contentOf(save: RemoteSave): ByteArray =
        places.resolve(save.name)?.takeIf { it.isFile }?.readBytes()?.takeIf { sha1(it) == save.sha } ?: api.download(save)

    private suspend fun useCloud(save: RemoteSave) {
        write(save.name, contentOf(save), save.time)
        agree(save.name, save.sha)
    }

    /** Puts an earlier copy back. It counts as a change on this device, so it is uploaded like one. */
    fun restore(name: String, version: SaveVersion) = write(name, version.file.readBytes(), now())

    private fun write(name: String, bytes: ByteArray, time: Long) {
        val target = checkNotNull(places.resolve(name))
        val install = places.installCopy(name)
        places.visible(name)?.takeIf { it.isFile }?.let { history.add(name, it.readBytes(), it.lastModified(), fromCloud = false) }
        listOfNotNull(target, install).forEach { file ->
            file.parentFile?.mkdirs()
            val temp = File(file.parentFile, file.name + ".vexa-tmp")
            temp.writeBytes(bytes)
            moveOver(temp, file)
            file.setReadable(true, false)
            file.setLastModified(time)
        }
    }

    private companion object { const val MAX_UPLOAD = 100 * 1024 * 1024; const val PARALLEL = 6 }
}

private fun moveOver(from: File, to: File) {
    Files.move(from.toPath(), to.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE)
}

internal fun sha1(bytes: ByteArray): String =
    MessageDigest.getInstance("SHA-1").digest(bytes).joinToString("") { "%02x".format(it) }
