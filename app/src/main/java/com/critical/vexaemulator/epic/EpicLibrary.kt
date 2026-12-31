package com.critical.vexaemulator.epic

import android.content.Context
import com.critical.vexaemulator.guest.CustomGuestStore
import com.critical.vexaemulator.guest.GuestProgram
import java.io.File
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import org.json.JSONObject

data class EpicGame(val appName: String, val title: String, val installed: Boolean,
                    val requiresLauncher: Boolean, val needsVerification: Boolean, val executable: String)
data class EpicState(val busy: Boolean = false, val phase: String = "", val displayName: String = "",
                     val signedIn: Boolean = false, val games: List<EpicGame> = emptyList(), val error: String = "")

object EpicLibrary {
    private val mutable = MutableStateFlow(EpicState())
    val state = mutable.asStateFlow()

    suspend fun operation(context: Context, action: String, fields: JSONObject = JSONObject()) {
        if (mutable.value.busy) return
        mutable.value = mutable.value.copy(busy = true, error = "", phase = when (action) {
            "auth" -> "Signing in to Epic Games"
            "library" -> "Loading Epic library"
            "install" -> "Downloading game · cancelling keeps files for resume"
            "repair" -> "Checking and repairing game files"
            "import" -> "Checking imported game files"
            "check" -> "Checking Epic backend"
            else -> "Updating Epic account"
        })
        try {
            val data = LegendaryBackend.call(context.applicationContext, action, fields)
            var next = mutable.value.copy(busy = false, phase = if (action == "check") "Epic backend is ready" else "")
            if (data.has("signedIn")) next = next.copy(signedIn = data.optBoolean("signedIn"), displayName = data.optString("displayName"))
            data.optJSONArray("games")?.let { array ->
                CustomGuestStore.load(context)
                val games = (0 until array.length()).map { index ->
                    val game = array.getJSONObject(index)
                    EpicGame(game.getString("appName"), game.getString("title"), game.optBoolean("installed"),
                        game.optBoolean("requiresLauncher"), game.optBoolean("needsVerification"), game.optString("executable"))
                }
                next = next.copy(games = games)
                for (game in games.filter { it.installed }) {
                    val id = EpicIdentity.key(game.appName)
                    val directory = CustomGuestStore.guestDir(context, id).canonicalFile
                    val existing = CustomGuestStore.programs().firstOrNull { it.id == id }
                    CustomGuestStore.save(context, buildProgram(game, directory, existing))
                }
            }
            mutable.value = next
            if (action == "auth") operation(context, "library")
        } catch (cancelled: CancellationException) {
            mutable.value = mutable.value.copy(busy = false, phase = "Stopped. Downloaded files are kept for resume.")
            throw cancelled
        } catch (error: Exception) {
            mutable.value = mutable.value.copy(busy = false, phase = "", error = error.message ?: "Epic operation failed")
        }
    }

    internal fun buildProgram(game: EpicGame, guestDirectory: File, existing: GuestProgram?): GuestProgram {
        val id = EpicIdentity.key(game.appName)
        val directory = guestDirectory.canonicalFile
        val executable = File(game.executable).canonicalFile
        require(executable.path.startsWith(directory.path + File.separator)) { "Import game files into ${directory.path}" }
        return GuestProgram(
            id = id,
            title = game.title,
            summary = if (game.requiresLauncher) "Epic Games · Rockstar Launcher required" else "Epic Games · Windows",
            assetPath = "",
            fileName = executable.relativeTo(directory).path.replace('\\', '/'),
            args = existing?.args.orEmpty(),
            env = existing?.env.orEmpty().filterNot { it.startsWith("VEXA_EPIC_APP=") } +
                "VEXA_EPIC_APP=${game.appName}",
            preinstalled = true,
            arch = "x86_64",
            iconFile = existing?.iconFile,
            userAdded = true,
            workingDirectory = existing?.workingDirectory.orEmpty(),
            system = "windows",
        )
    }
}
