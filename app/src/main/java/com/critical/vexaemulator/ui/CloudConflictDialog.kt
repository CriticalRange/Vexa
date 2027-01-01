package com.critical.vexaemulator.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.critical.vexaemulator.steam.CloudChoice
import com.critical.vexaemulator.steam.CloudConflict
import com.critical.vexaemulator.ui.theme.MonospaceTypography
import com.critical.vexaemulator.ui.theme.OverlineStyle
import com.critical.vexaemulator.ui.theme.VexaTheme
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

// Shown while the launch waits on the Steam Cloud step: these saves changed here
// and in the cloud since they last agreed. The player picks a side for each.
@Composable
fun CloudConflictDialog(conflicts: List<CloudConflict>, onChoice: (Map<String, CloudChoice>) -> Unit) {
    val c = VexaTheme.colors
    // No default: a wrong one picked by a hurried tap would hide somebody's progress.
    var picked by remember(conflicts) { mutableStateOf(mapOf<String, CloudChoice>()) }
    Box(
        Modifier.fillMaxSize().background(c.bgBase.copy(alpha = 0.85f)),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            Modifier
                .width(520.dp)
                .padding(vertical = 10.dp)
                .clip(RoundedCornerShape(18.dp))
                .background(c.surface1)
                .border(1.dp, c.hairline, RoundedCornerShape(18.dp))
                .padding(18.dp),
        ) {
            Text("STEAM CLOUD", style = OverlineStyle.copy(color = c.textTertiary))
            Spacer(Modifier.height(4.dp))
            Text(
                "Which save do you want to play?",
                style = MaterialTheme.typography.headlineSmall.copy(color = c.textPrimary, fontWeight = FontWeight.SemiBold),
            )
            Spacer(Modifier.height(4.dp))
            Text(
                "Both copies changed. Your pick replaces the other one, which stays in the game's Steam Cloud saves list.",
                style = MonospaceTypography.labelSmall.copy(color = c.textSecondary),
            )
            Spacer(Modifier.height(10.dp))
            Column(Modifier.heightIn(max = 190.dp).verticalScroll(rememberScrollState())) {
                conflicts.forEach { save ->
                    Text(
                        save.name.substringAfterLast('/'),
                        style = MaterialTheme.typography.titleSmall.copy(color = c.textPrimary),
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Spacer(Modifier.height(4.dp))
                    Row(Modifier.fillMaxWidth()) {
                        SaveSide("This device", save.localMtime, save.localSize, picked[save.name] == CloudChoice.Local, Modifier.weight(1f)) {
                            picked = picked + (save.name to CloudChoice.Local)
                        }
                        Spacer(Modifier.width(8.dp))
                        SaveSide("Steam Cloud", save.remoteTime, save.remoteSize, picked[save.name] == CloudChoice.Remote, Modifier.weight(1f)) {
                            picked = picked + (save.name to CloudChoice.Remote)
                        }
                    }
                    Spacer(Modifier.height(10.dp))
                }
            }
            Row(Modifier.fillMaxWidth()) {
                if (conflicts.size > 1) {
                    GhostButton(
                        text = "All device",
                        onClick = { picked = conflicts.associate { it.name to CloudChoice.Local } },
                        modifier = Modifier.weight(1f),
                    )
                    Spacer(Modifier.width(8.dp))
                    GhostButton(
                        text = "All cloud",
                        onClick = { picked = conflicts.associate { it.name to CloudChoice.Remote } },
                        modifier = Modifier.weight(1f),
                    )
                    Spacer(Modifier.width(8.dp))
                }
                VexaButton(
                    text = "Play",
                    onClick = { onChoice(picked) },
                    enabled = picked.size == conflicts.size,
                    height = 48.dp,
                    modifier = Modifier.weight(1f),
                )
            }
        }
    }
}

@Composable
private fun SaveSide(label: String, time: Long, size: Long, selected: Boolean, modifier: Modifier, onClick: () -> Unit) {
    val c = VexaTheme.colors
    Column(
        modifier
            .clip(RoundedCornerShape(12.dp))
            .background(if (selected) c.soft(c.plasma) else c.surface2)
            .border(1.dp, if (selected) c.plasma else c.hairline, RoundedCornerShape(12.dp))
            .clickable(onClick = onClick)
            .padding(horizontal = 12.dp, vertical = 8.dp),
    ) {
        Text(label, style = MaterialTheme.typography.titleSmall.copy(color = c.textPrimary))
        Text("${saveDate(time)} · ${saveSize(size)}", style = MonospaceTypography.labelSmall.copy(color = c.textSecondary))
    }
}

internal fun saveDate(time: Long): String =
    if (time > 0) SimpleDateFormat("d MMM yyyy HH:mm", Locale.getDefault()).format(Date(time)) else "unknown date"

internal fun saveSize(bytes: Long): String = when {
    bytes < 1024 -> "$bytes B"
    bytes < 1024 * 1024 -> "${(bytes + 512) / 1024} KB"
    else -> String.format(Locale.getDefault(), "%.1f MB", bytes / 1048576.0)
}
