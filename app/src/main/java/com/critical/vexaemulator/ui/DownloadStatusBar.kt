package com.critical.vexaemulator.ui

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.TextButton
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.critical.vexaemulator.steam.library.DepotProgress
import com.critical.vexaemulator.ui.theme.VexaTheme
import java.util.Locale

@Composable
fun DownloadStatusBar(
    appId: Int,
    title: String,
    progress: DepotProgress,
    onPauseResume: () -> Unit,
    onCancel: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val c = VexaTheme.colors
    val logo = rememberSteamImage(
        listOf("https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/$appId/header.jpg"),
    )
    val image = remember(logo) { logo?.asImageBitmap() }
    val indeterminate = !progress.fraction.isFinite() || progress.fraction < 0f
    val speed = when {
        progress.paused -> "Paused"
        indeterminate -> progress.label
        else -> String.format(Locale.US, "%.1f MB/s", progress.bytesPerSecond / (1024.0 * 1024.0))
    }
    val sizes = formatTransfer(progress.receivedBytes, progress.totalBytes)
    val percent = if (indeterminate) "" else "${(progress.fraction.coerceIn(0f, 1f) * 100).toInt()}%"
    val context = LocalContext.current

    var confirmCancel by remember(appId) { mutableStateOf(false) }
    if (confirmCancel) {
        AlertDialog(
            onDismissRequest = { confirmCancel = false },
            title = { Text("Cancel download?") },
            text = { Text("Stop downloading $title? You can start the download again from the game page.") },
            confirmButton = { TextButton(onClick = { confirmCancel = false; onCancel() }) { Text("Cancel download") } },
            dismissButton = { TextButton(onClick = { confirmCancel = false }) { Text("Keep downloading") } },
        )
    }
    Column(
        modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(c.surface2).padding(12.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Row(
            Modifier.fillMaxWidth().clickable { openDownloadingProgram(context, appId) },
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Box(Modifier.size(44.dp).clip(RoundedCornerShape(8.dp)).background(c.surface3)) {
                if (image != null) Image(image, contentDescription = null,
                    modifier = Modifier.fillMaxWidth().fillMaxHeight(), contentScale = ContentScale.Crop)
            }
            Spacer(Modifier.width(12.dp))
            Column(Modifier.weight(1f)) {
                GameStatusLabel(currentGameStatus("steam-$appId", ready = false))
                Text(title, style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.SemiBold,
                    color = c.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
                Text(if (indeterminate) speed else "$percent · $speed · $sizes", style = MaterialTheme.typography.labelMedium,
                    color = c.textSecondary, maxLines = 2, overflow = TextOverflow.Ellipsis)
            }
        }
        val bar = Modifier.fillMaxWidth().height(6.dp).clip(RoundedCornerShape(3.dp))
        if (indeterminate && !progress.paused) {
            LinearProgressIndicator(modifier = bar, color = c.plasma, trackColor = c.surface3)
        } else {
            LinearProgressIndicator(progress = { progress.fraction.takeIf { it.isFinite() }?.coerceIn(0f, 1f) ?: 0f },
                modifier = bar, color = c.plasma, trackColor = c.surface3)
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            GhostButton(if (progress.paused) "Resume" else "Pause", onPauseResume, Modifier.weight(1f))
            GhostButton("Cancel", { confirmCancel = true }, Modifier.weight(1f))
        }
    }
}

private fun openDownloadingProgram(context: android.content.Context, appId: Int) {
    val id = "steam-$appId"
    val intent = android.content.Intent(context, com.critical.vexaemulator.ProgramActivity::class.java)
    if (com.critical.vexaemulator.guest.GuestCatalog.find(id) != null) {
        intent.putExtra(com.critical.vexaemulator.ProgramActivity.EXTRA_PROGRAM_ID, id)
    } else {
        intent.putExtra(com.critical.vexaemulator.ProgramActivity.EXTRA_APP_ID, appId)
    }
    context.startActivity(intent)
}

private fun formatTransfer(receivedBytes: Long, totalBytes: Long): String {
    val gbCut = 1000L * 1024L * 1024L
    return if (totalBytes > gbCut) {
        val unit = 1024.0 * 1024.0 * 1024.0
        String.format(Locale.US, "%.1f / %.1f GB", receivedBytes / unit, totalBytes / unit)
    } else {
        val unit = 1024.0 * 1024.0
        String.format(Locale.US, "%.1f / %.1f MB", receivedBytes / unit, totalBytes / unit)
    }
}
