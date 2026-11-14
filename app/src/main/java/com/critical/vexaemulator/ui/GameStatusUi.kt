package com.critical.vexaemulator.ui

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import com.critical.vexaemulator.state.*
import com.critical.vexaemulator.ui.theme.VexaTheme

@Composable
fun currentGameStatus(
    programId: String, steamAppId: String? = null, ready: Boolean,
    owned: Boolean = true, detailsKnown: Boolean = true, installable: Boolean = false,
): GameStatus {
    val states by GameStatuses.state.collectAsState()
    return gameStatus(states[gameKey(programId, steamAppId)], ready, owned, detailsKnown, installable)
}

@Composable
fun GameStatusLabel(status: GameStatus, modifier: Modifier = Modifier) {
    val c = VexaTheme.colors
    Text(status.phase.label, modifier = modifier, style = MaterialTheme.typography.labelMedium,
        color = when (status.phase) {
            GamePhase.Failed -> c.error
            GamePhase.Ready, GamePhase.Running -> c.success
            GamePhase.Paused, GamePhase.Cancelled -> c.warning
            else -> c.textSecondary
        })
}
