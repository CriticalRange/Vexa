package com.critical.vexaemulator.state

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update

enum class GamePhase(val label: String) {
    Available("Available to download"), Unavailable("Download unavailable"), NotOwned("Not in your library"),
    Checking("Checking availability"), Queued("Queued"), Downloading("Downloading"), Paused("Paused"),
    Cancelled("Download cancelled"), Ready("Ready to play"), Starting("Starting"), Running("Running"), Failed("Needs attention"),
}
data class GameIssue(val explanation: String, val downloadBuild: String? = null, val signIn: Boolean = false)
data class GameStatus(val phase: GamePhase, val issue: GameIssue? = null)

/** UI-process session state. Installation/ownership remain derived from the catalog. */
class GameStatusRegistry {
    private val values = MutableStateFlow<Map<String, GameStatus>>(emptyMap())
    val state = values.asStateFlow()
    fun set(id: String, phase: GamePhase) { values.update { it + (id to GameStatus(phase)) } }
    fun fail(id: String, issue: GameIssue) { values.update { it + (id to GameStatus(GamePhase.Failed, issue)) } }
    fun clear(id: String) { values.update { it - id } }
    fun endSession(id: String) {
        values.update { map ->
            if (map[id]?.phase in setOf(GamePhase.Starting, GamePhase.Running)) map - id else map
        }
    }
}
val GameStatuses = GameStatusRegistry()
fun gameKey(programId: String, steamAppId: String? = null): String =
    steamAppId?.toIntOrNull()?.takeIf { it > 0 }?.let { "steam-$it" } ?: programId

fun gameStatus(
    transient: GameStatus?, ready: Boolean, owned: Boolean = true,
    detailsKnown: Boolean = true, installable: Boolean = false,
): GameStatus = transient ?: GameStatus(when {
    ready -> GamePhase.Ready
    !owned -> GamePhase.NotOwned
    !detailsKnown -> GamePhase.Checking
    installable -> GamePhase.Available
    else -> GamePhase.Unavailable
})
