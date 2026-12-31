package com.critical.vexaemulator

import android.content.Intent
import android.net.Uri
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import com.critical.vexaemulator.epic.*
import com.critical.vexaemulator.ui.*
import com.critical.vexaemulator.ui.theme.VexaEmulatorTheme
import com.critical.vexaemulator.ui.theme.VexaTheme
import com.critical.vexaemulator.ui.theme.resolveDark
import java.io.File
import kotlinx.coroutines.launch
import org.json.JSONObject

class EpicActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        VexaPrefs.init(this)
        enableEdgeToEdge()
        setContent {
            VexaEmulatorTheme(darkTheme = VexaPrefs.themeMode.resolveDark()) {
                EpicScreen { finish() }
            }
        }
    }
}

@Composable
private fun EpicScreen(onBack: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val state by EpicLibrary.state.collectAsState()
    var code by remember { mutableStateOf("") }
    var search by remember { mutableStateOf("") }
    var importing by remember { mutableStateOf<String?>(null) }
    val colors = VexaTheme.colors
    LaunchedEffect(Unit) {
        EpicLibrary.operation(context, "status")
        if (EpicLibrary.state.value.signedIn) EpicLibrary.operation(context, "library")
    }
    LazyColumn(Modifier.fillMaxSize().background(colors.bgBase).statusBarsPadding().navigationBarsPadding(),
        contentPadding = PaddingValues(20.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        item { SubscreenHeader(title = "Epic Games", onBack = onBack) }
        item {
            Text(if (state.signedIn) "Signed in as ${state.displayName}" else "Connect your Epic Games account", color = colors.textPrimary)
            Text("Windows games run through GameActivity. Games using Rockstar or another launcher still need that launcher.", color = colors.textSecondary)
        }
        if (state.busy) item {
            LinearProgressIndicator(Modifier.fillMaxWidth())
            Text(state.phase, color = colors.textSecondary)
            if (state.phase.startsWith("Downloading") || state.phase.startsWith("Checking and repairing")) {
                SecondaryButton("Stop · keep files for resume", { EpicTransferService.stop(context) }, Modifier.fillMaxWidth())
            }
        }
        if (state.error.isNotBlank()) item { Text(state.error, color = colors.textSecondary) }
        if (state.phase.isNotBlank() && !state.busy) item { Text(state.phase, color = colors.textSecondary) }
        if (!state.signedIn) {
            item {
                SecondaryButton("Open Epic sign-in", {
                    context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse("https://legendary.gl/epiclogin")))
                }, Modifier.fillMaxWidth(), enabled = !state.busy)
                Text("Sign in in your browser. Paste the authorizationCode value or JSON response below. Your password stays in the browser.", color = colors.textSecondary)
            }
            item {
                OutlinedTextField(code, { code = it }, Modifier.fillMaxWidth(), label = { Text("Authorization code") },
                    visualTransformation = PasswordVisualTransformation(), enabled = !state.busy)
                SecondaryButton("Connect account", {
                    val input = code; code = ""
                    scope.launch { EpicLibrary.operation(context, "auth", JSONObject().put("code", input)) }
                }, Modifier.fillMaxWidth(), enabled = !state.busy && code.isNotBlank())
                SecondaryButton("Check backend", {
                    scope.launch { EpicLibrary.operation(context, "check", JSONObject().put("network", true)) }
                }, Modifier.fillMaxWidth(), enabled = !state.busy)
            }
        } else {
            item {
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    SecondaryButton("Refresh", { scope.launch { EpicLibrary.operation(context, "library") } }, Modifier.weight(1f), enabled = !state.busy)
                    SecondaryButton("Sign out", { scope.launch { EpicLibrary.operation(context, "logout") } }, Modifier.weight(1f), enabled = !state.busy)
                }
                OutlinedTextField(search, { search = it }, Modifier.fillMaxWidth(), label = { Text("Search your games") }, singleLine = true)
                if (state.games.isEmpty() && !state.busy) Text("No Windows games found. Refresh to retry.", color = colors.textSecondary)
            }
            items(state.games.filter { it.title.contains(search, ignoreCase = true) }, key = { it.appName }) { game ->
                SectionCard(Modifier.fillMaxWidth()) {
                    Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(game.title, color = colors.textPrimary)
                        Text(when {
                            game.installed && game.needsVerification -> "Installed · verification recommended"
                            game.installed -> "Installed"
                            else -> "Not installed"
                        }, color = colors.textSecondary)
                        if (game.requiresLauncher) Text("Rockstar Launcher sign-in is required.", color = colors.textSecondary)
                        if (game.installed) {
                            SecondaryButton("Play", {
                                context.startActivity(Intent(context, GameActivity::class.java)
                                    .putExtra(GameActivity.EXTRA_PROGRAM_ID, EpicIdentity.key(game.appName)))
                            }, Modifier.fillMaxWidth(), enabled = !state.busy)
                            SecondaryButton("Update / resume", { EpicTransferService.start(context, game.appName) }, Modifier.fillMaxWidth(), enabled = !state.busy)
                            SecondaryButton("Verify / repair", { EpicTransferService.start(context, game.appName, repair = true) }, Modifier.fillMaxWidth(), enabled = !state.busy)
                        } else {
                            SecondaryButton("Download / resume", { EpicTransferService.start(context, game.appName) }, Modifier.fillMaxWidth(), enabled = !state.busy)
                            SecondaryButton("Import files from PC", { importing = game.appName }, Modifier.fillMaxWidth(), enabled = !state.busy)
                            if (importing == game.appName) {
                                val path = File(context.filesDir, "guests/${EpicIdentity.key(game.appName)}").path
                                Text("Copy the complete Windows game folder here, including .egstore when available:\n$path", color = colors.textSecondary)
                                SecondaryButton("Files copied · import", {
                                    scope.launch { EpicLibrary.operation(context, "import", JSONObject().put("appName", game.appName).put("path", path)) }
                                }, Modifier.fillMaxWidth(), enabled = !state.busy)
                            }
                        }
                    }
                }
            }
        }
    }
}
