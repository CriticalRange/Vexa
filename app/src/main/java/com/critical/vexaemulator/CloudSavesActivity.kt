package com.critical.vexaemulator

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import com.critical.vexaemulator.steam.CloudEntry
import com.critical.vexaemulator.steam.CloudGame
import com.critical.vexaemulator.steam.CloudState
import com.critical.vexaemulator.steam.SteamCloudSync
import com.critical.vexaemulator.steam.SteamLink
import com.critical.vexaemulator.ui.SecondaryButton
import com.critical.vexaemulator.ui.SectionCard
import com.critical.vexaemulator.ui.VexaPrefs
import com.critical.vexaemulator.ui.saveDate
import com.critical.vexaemulator.ui.saveSize
import com.critical.vexaemulator.ui.theme.MonospaceTypography
import com.critical.vexaemulator.ui.theme.VexaEmulatorTheme
import com.critical.vexaemulator.ui.theme.VexaTheme
import com.critical.vexaemulator.ui.theme.resolveDark
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch

/** Lists a game's saves on this device and in Steam Cloud, and lets the player pick which one to use. */
class CloudSavesActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        VexaPrefs.init(this)
        val appId = intent.getIntExtra(EXTRA_APP_ID, 0)
        enableEdgeToEdge()
        setContent {
            VexaEmulatorTheme(darkTheme = VexaPrefs.themeMode.resolveDark()) {
                CloudSavesScreen(remember { SteamCloudSync.knownGame(this, appId) }) { finish() }
            }
        }
    }

    companion object { const val EXTRA_APP_ID = "appId" }
}

private class PendingAction(val title: String, val text: String, val run: suspend () -> String)

@Composable
private fun CloudSavesScreen(game: CloudGame?, onBack: () -> Unit) {
    val c = VexaTheme.colors
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var entries by remember { mutableStateOf<List<CloudEntry>?>(null) }
    var message by remember { mutableStateOf<String?>(null) }
    var busy by remember { mutableStateOf(false) }
    var pending by remember { mutableStateOf<PendingAction?>(null) }
    var open by remember { mutableStateOf<String?>(null) }

    suspend fun work(block: suspend () -> String?) {
        if (game == null) return
        busy = true
        try {
            message = block()
            entries = SteamCloudSync.entries(context, game)
        } catch (error: CancellationException) {
            throw error
        } catch (error: Throwable) {
            message = "That did not work: ${error.message ?: error.javaClass.simpleName}"
        } finally {
            busy = false
        }
    }
    LaunchedEffect(game) {
        work { runCatching { SteamLink.ensureOnline(context) }.onFailure { if (it is CancellationException) throw it }; null }
    }

    Column(
        Modifier.fillMaxSize().background(c.bgBase).verticalScroll(rememberScrollState())
            .statusBarsPadding().navigationBarsPadding().padding(horizontal = 20.dp),
    ) {
        Spacer(Modifier.height(4.dp))
        SubscreenHeader(title = "Steam Cloud saves", onBack = onBack)
        Spacer(Modifier.height(16.dp))
        val list = entries
        val note = when {
            game == null -> "Start the game once. Its saves are listed here after that."
            busy -> "Checking Steam Cloud…"
            message != null -> message
            list.isNullOrEmpty() -> "No saves yet."
            list.all { it.state == null } -> "Steam Cloud cannot be reached. Saves on this device and earlier copies are shown."
            else -> "Saves are uploaded when you close the game. Tap one to choose a copy."
        }
        Text(note.orEmpty(), style = MaterialTheme.typography.bodyMedium.copy(color = c.textSecondary))
        Spacer(Modifier.height(16.dp))
        if (game != null) list.orEmpty().forEach { entry ->
            val name = entry.name.substringAfterLast('/')
            SaveCard(
                entry, expanded = open == entry.name, enabled = !busy,
                onClick = { open = if (open == entry.name) null else entry.name },
                onUseCloud = {
                    pending = PendingAction("Use the cloud save?",
                        "$name from ${saveDate(entry.cloudTime ?: 0)} replaces the save on this device. The current one is kept as an earlier copy.") {
                        SteamCloudSync.useCloud(context, game, entry.name)
                        "$name now comes from Steam Cloud."
                    }
                },
                onUpload = {
                    pending = PendingAction("Upload this save?",
                        "$name on this device replaces the one in Steam Cloud, for all your computers. The cloud copy is kept here as an earlier copy.") {
                        val result = SteamCloudSync.push(context, game, setOf(entry.name))
                        if (result.uploaded > 0) "$name is now in Steam Cloud." else "$name was not uploaded: ${result.summary()}."
                    }
                },
                onRestore = { version ->
                    pending = PendingAction("Use this earlier copy?",
                        "$name from ${saveDate(version.time)} replaces the save on this device, and the one in Steam Cloud after your next session.") {
                        SteamCloudSync.restore(context, game, entry.name, version)
                        "$name was restored on this device."
                    }
                },
            )
            Spacer(Modifier.height(10.dp))
        }
        Spacer(Modifier.height(20.dp))
    }

    pending?.let { action ->
        AlertDialog(
            onDismissRequest = { pending = null },
            containerColor = c.bgElevated,
            title = { Text(action.title, color = c.textPrimary) },
            text = { Text(action.text, color = c.textSecondary) },
            confirmButton = {
                TextButton(onClick = { pending = null; scope.launch { work(action.run) } }) { Text("Use it", color = c.plasma) }
            },
            dismissButton = { TextButton(onClick = { pending = null }) { Text("Cancel", color = c.textSecondary) } },
        )
    }
}

@Composable
private fun SaveCard(
    entry: CloudEntry,
    expanded: Boolean,
    enabled: Boolean,
    onClick: () -> Unit,
    onUseCloud: () -> Unit,
    onUpload: () -> Unit,
    onRestore: (com.critical.vexaemulator.steam.SaveVersion) -> Unit,
) {
    val c = VexaTheme.colors
    val small = MonospaceTypography.labelSmall.copy(color = c.textSecondary)
    SectionCard(Modifier.fillMaxWidth()) {
        Column(Modifier.fillMaxWidth().clickable(onClick = onClick).padding(14.dp)) {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                Text(entry.name.substringAfterLast('/'), Modifier.weight(1f),
                    style = MaterialTheme.typography.titleSmall.copy(color = c.textPrimary))
                Text(
                    when (entry.state) {
                        CloudState.Synced -> "Same in cloud"
                        CloudState.OnlyCloud -> "Only in cloud"
                        CloudState.OnlyDevice -> "Only on device"
                        CloudState.DeviceNewer -> "Newer on device"
                        CloudState.CloudNewer -> "Newer in cloud"
                        CloudState.Conflict -> "Two versions"
                        null -> "Cloud unknown"
                    },
                    style = small.copy(color = when (entry.state) {
                        CloudState.Synced -> c.success
                        CloudState.Conflict -> c.warning
                        else -> c.textSecondary
                    }),
                )
            }
            Spacer(Modifier.height(4.dp))
            entry.localTime?.let { Text("Device  ${saveDate(it)} · ${saveSize(entry.localSize ?: 0)}", style = small) }
            entry.cloudTime?.let { Text("Cloud   ${saveDate(it)} · ${saveSize(entry.cloudSize ?: 0)}", style = small) }
            if (!expanded) return@Column
            val differs = entry.state != null && entry.state != CloudState.Synced
            if (differs && entry.cloudTime != null) {
                Spacer(Modifier.height(10.dp))
                SecondaryButton("Use the cloud save", onUseCloud, Modifier.fillMaxWidth(), enabled = enabled)
            }
            if (differs && entry.localTime != null) {
                Spacer(Modifier.height(8.dp))
                SecondaryButton("Upload the device save", onUpload, Modifier.fillMaxWidth(), enabled = enabled)
            }
            Spacer(Modifier.height(10.dp))
            Text(if (entry.versions.isEmpty()) "No earlier copies." else "Earlier copies", style = small)
            entry.versions.forEach { version ->
                Spacer(Modifier.height(6.dp))
                SecondaryButton(
                    "${saveDate(version.time)} · ${saveSize(version.size)} · ${if (version.fromCloud) "cloud" else "device"}",
                    { onRestore(version) }, Modifier.fillMaxWidth(), enabled = enabled,
                )
            }
        }
    }
}
