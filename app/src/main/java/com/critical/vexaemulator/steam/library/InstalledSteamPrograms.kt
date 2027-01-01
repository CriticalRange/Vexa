package com.critical.vexaemulator.steam.library

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.nio.file.Files
import java.nio.file.StandardCopyOption

data class InstalledSteamProgram(
    val id: String,
    val title: String,
    val appId: Int,
    val relativePath: String,
    val fileName: String,
    val args: List<String> = emptyList(),
    val workingDirectory: String = "",
    /** "windows" or "linux". Empty on records written before the field existed. */
    val os: String = "",
)

// Finished downloads are also merged into GuestCatalog.userPrograms by CustomGuestStore.load.
object InstalledSteamPrograms {
    private val gate = Any()
    private const val relativeFile = "steam-library/installed.json"

    fun variantId(appId: Int, build: SteamBuild) = "steam-$appId-${build.os}"

    fun hasBuild(context: Context, appId: Int, build: SteamBuild): Boolean =
        hasBuild(context.filesDir, read(context), appId, build)

    internal fun hasBuild(
        filesDir: File,
        programs: List<InstalledSteamProgram>,
        appId: Int,
        build: SteamBuild,
    ): Boolean =
        programs.any { item ->
            if (item.appId != appId) return@any false
            val os = item.os.ifBlank {
                when (com.critical.vexaemulator.runtime.GuestExecutableFormats.detect(
                    File(filesDir, "${item.relativePath}/${item.fileName}"))) {
                    com.critical.vexaemulator.runtime.GuestExecutableFormat.PE -> "windows"
                    com.critical.vexaemulator.runtime.GuestExecutableFormat.ELF -> "linux"
                    else -> ""
                }
            }
            os == build.os
        }

    fun read(context: Context): List<InstalledSteamProgram> = synchronized(gate) {
        val file = File(context.filesDir, relativeFile)
        if (!file.isFile) return emptyList()
        return runCatching {
            val array = JSONObject(file.readText()).optJSONArray("programs") ?: JSONArray()
            buildList {
                for (index in 0 until array.length()) {
                    val item = array.optJSONObject(index) ?: continue
                    val id = item.optString("id")
                    val title = item.optString("title")
                    val appId = item.optInt("appId")
                    val relativePath = item.optString("relativePath")
                    val fileName = item.optString("fileName")
                    if (id.isBlank() || appId <= 0 || relativePath.isBlank() || fileName.isBlank()) continue
                    val os = item.optString("os")
                    add(
                        InstalledSteamProgram(
                            id = id,
                            title = title.ifBlank { "App $appId" },
                            appId = appId,
                            relativePath = relativePath,
                            fileName = repairedFileName(File(context.filesDir, relativePath), fileName, os),
                            args = item.optJSONArray("args")?.let { args ->
                                List(args.length()) { args.optString(it) }
                            } ?: emptyList(),
                            workingDirectory = item.optString("workingDirectory"),
                            os = os,
                        ),
                    )
                }
            }
        }.getOrDefault(emptyList())
    }

    /** Older versions could record a library such as libSDL2-2.0.so.0 as the game's executable. */
    internal fun repairedFileName(root: File, fileName: String, os: String): String {
        if (os != SteamBuild.Linux.os || SteamDepotDownloader.isLaunchCandidate(File(fileName).name)) return fileName
        return SteamDepotDownloader.resolveExecutable(root, null, SteamBuild.Linux) ?: fileName
    }

    fun upsert(context: Context, program: InstalledSteamProgram) {
        synchronized(gate) {
            val current = read(context).filterNot { it.id == program.id } + program
            val array = JSONArray()
            current.forEach { item ->
                array.put(
                    JSONObject()
                        .put("id", item.id)
                        .put("title", item.title)
                        .put("appId", item.appId)
                        .put("relativePath", item.relativePath)
                        .put("fileName", item.fileName)
                        .put("args", JSONArray(item.args))
                        .put("workingDirectory", item.workingDirectory)
                        .put("os", item.os),
                )
            }
            val file = File(context.filesDir, relativeFile)
            file.parentFile?.mkdirs()
            val temp = File(file.parentFile, "${file.name}.tmp")
            temp.writeText(JSONObject().put("programs", array).toString())
            Files.move(temp.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
        }
        // CustomGuestStore.load takes its own lock and calls read: avoid lock inversion.
        com.critical.vexaemulator.guest.CustomGuestStore.load(context)
    }
}
