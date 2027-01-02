package com.critical.vexaemulator

import com.critical.vexaemulator.state.*
import com.critical.vexaemulator.ui.currentGameStatus
import com.critical.vexaemulator.ui.GameStatusLabel
import com.critical.vexaemulator.ui.SecondaryButton
import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.SizeTransform
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.critical.vexaemulator.guest.CustomGuestStore
import com.critical.vexaemulator.guest.GuestCatalog
import com.critical.vexaemulator.guest.GuestProgram
import com.critical.vexaemulator.logging.LogCategory
import com.critical.vexaemulator.logging.LogLevel
import com.critical.vexaemulator.logging.VexaLogger
import com.critical.vexaemulator.steam.library.SteamBuild
import com.critical.vexaemulator.steam.library.SteamLibrary
import com.critical.vexaemulator.steam.library.InstalledSteamPrograms
import com.critical.vexaemulator.ui.DownloadStatusBar
import com.critical.vexaemulator.ui.MetaItem
import com.critical.vexaemulator.ui.MetadataRow
import com.critical.vexaemulator.ui.PanelSurface
import com.critical.vexaemulator.ui.SectionCard
import com.critical.vexaemulator.ui.SectionLabel
import com.critical.vexaemulator.ui.SteamGameHero
import com.critical.vexaemulator.ui.SwitchRow
import com.critical.vexaemulator.ui.TinyPill
import com.critical.vexaemulator.ui.VexaButton
import com.critical.vexaemulator.ui.VexaGlyph
import com.critical.vexaemulator.ui.VexaIcon
import com.critical.vexaemulator.ui.VexaPrefs
import com.critical.vexaemulator.ui.platformName
import com.critical.vexaemulator.ui.rememberSteamDetails
import com.critical.vexaemulator.ui.theme.ButtonShape
import com.critical.vexaemulator.ui.theme.CardShape
import com.critical.vexaemulator.ui.theme.VexaEmulatorTheme
import com.critical.vexaemulator.ui.theme.VexaMotion
import com.critical.vexaemulator.ui.theme.VexaTheme
import com.critical.vexaemulator.ui.theme.resolveDark
import com.critical.vexaemulator.ui.typeBadge
import kotlinx.coroutines.launch
import java.io.File

class ProgramActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        VexaPrefs.init(this)
        CustomGuestStore.load(this)
        val program = resolveProgram(intent) ?: run {
            finish()
            return
        }
        enableEdgeToEdge()
        setContent {
            VexaEmulatorTheme(darkTheme = VexaPrefs.themeMode.resolveDark()) {
                ProgramScreen(
                    program = program,
                    onBack = { finish() },
                    onStart = { launch ->
                        com.critical.vexaemulator.logging.LogStore.clear()
                        VexaLogger.log(
                            LogLevel.INFO,
                            LogCategory.ACTIVITY,
                            "Launch selected: ${launch.title}",
                            mapOf("source" to "program"),
                        )
                        startActivity(
                            Intent(this, GameActivity::class.java)
                                .putExtra(GameActivity.EXTRA_PROGRAM_ID, launch.id),
                        )
                    },
                )
            }
        }
    }

    companion object {
        const val EXTRA_PROGRAM_ID = "programId"
        const val EXTRA_APP_ID = "appId"

        fun resolveProgram(intent: Intent): com.critical.vexaemulator.guest.GuestProgram? {
            val id = intent.getStringExtra(EXTRA_PROGRAM_ID)
            if (id != null) return GuestCatalog.find(id)
            val appId = intent.getIntExtra(EXTRA_APP_ID, 0)
            if (appId <= 0) return null
            GuestCatalog.find("steam-$appId")?.let { return it }
            GuestCatalog.userPrograms.firstOrNull { it.steamAppId == appId.toString() }?.let { return it }
            val known = SteamLibrary.state.value.games.find { it.appId == appId }
            return com.critical.vexaemulator.guest.GuestProgram(
                id = "steam-$appId",
                title = known?.name ?: "App $appId",
                summary = "",
                assetPath = "",
                fileName = "",
                steamAppId = appId.toString(),
            )
        }
    }
}

@Composable
private fun ProgramScreen(
    program: com.critical.vexaemulator.guest.GuestProgram,
    onBack: () -> Unit,
    onStart: (com.critical.vexaemulator.guest.GuestProgram) -> Unit,
) {
    val c = VexaTheme.colors
    val context = androidx.compose.ui.platform.LocalContext.current
    val scope = rememberCoroutineScope()
    val detailsScroll = rememberScrollState()
    var retrying by remember { mutableStateOf(false) }
    val library by SteamLibrary.state.collectAsState()
    val appId = program.steamAppId?.toIntOrNull()
    val progress = appId?.let { library.downloads[it] }
    // The screen is opened before the depot exists, so keep reading the catalog after install.
    val launch = GuestCatalog.find(program.id)?.takeIf { it.fileName.isNotBlank() }
        ?: appId?.let { GuestCatalog.find("steam-$it") }?.takeIf { it.fileName.isNotBlank() }
        ?: appId?.let { id -> GuestCatalog.userPrograms.firstOrNull { it.steamAppId == id.toString() && it.fileName.isNotBlank() } }
        ?: program.takeIf { it.fileName.isNotBlank() }
    val described = launch ?: program
    val programId = described.id
    val canStart = launch != null
    val listed = appId?.let { id -> library.games.find { it.appId == id } }
    val installedLinux = appId?.let { InstalledSteamPrograms.hasBuild(context, it, SteamBuild.Linux) } == true
    val installedWindows = appId?.let { InstalledSteamPrograms.hasBuild(context, it, SteamBuild.Windows) } == true
    val canDownload = appId != null && progress == null && (!installedLinux || !installedWindows) &&
        listed?.installable != false && listed?.owned != false
    val status = currentGameStatus(program.id, program.steamAppId, canStart,
        owned = listed?.owned != false, detailsKnown = listed?.detailsReady != false,
        installable = canDownload)
    val sessionActive = status.phase == GamePhase.Starting || status.phase == GamePhase.Running
    val details = rememberSteamDetails(program)
    var showTechnical by remember(programId) { mutableStateOf(false) }
    var vulkan by remember(programId) { mutableStateOf(VexaPrefs.vulkanFor(programId)) }
    var pad by remember(programId) { mutableStateOf(VexaPrefs.padFor(programId)) }
    var uncapped by remember(programId) { mutableStateOf(VexaPrefs.uncappedFor(programId)) }
    var detailedHud by remember(programId) { mutableStateOf(VexaPrefs.detailedDxvkHudFor(programId)) }
    var padKeys by remember(programId) { mutableStateOf(VexaPrefs.padKeysFor(programId)) }
    var wineDriver by remember(programId) { mutableStateOf(VexaPrefs.wineDriverFor(programId)) }
    val isEpic = described.env.any { it.startsWith("VEXA_EPIC_APP=") }
    var steamClient by remember(programId) {
        mutableStateOf(VexaPrefs.steamClientFor(programId) ?: (com.critical.vexaemulator.steam.SteamGameIdentity.appId(described) != null))
    }
    var stretch by remember(programId) { mutableStateOf(VexaPrefs.stretchFor(programId)) }
    var actionHeight by remember { mutableIntStateOf(0) }
    val actionBottom = with(LocalDensity.current) { actionHeight.toDp() } + 16.dp
    BoxWithConstraints(Modifier.fillMaxSize().background(c.bgBase)) {
        val actionMaxHeight = maxHeight * 0.45f
        Column(
            Modifier
                .fillMaxSize()
                .verticalScroll(detailsScroll)
                .statusBarsPadding()
                .padding(horizontal = 20.dp)
                .padding(bottom = actionBottom),
        ) {
            Spacer(Modifier.height(4.dp))
            SubscreenHeader(title = "Game details", onBack = onBack)
            Spacer(Modifier.height(16.dp))
            val platform =
                described.platformName(
                    File(CustomGuestStore.guestDir(context, described.id), described.fileName),
                )
            SteamGameHero(program, details, platform)
            Text(
                text = if (showTechnical) "Hide launch details" else "Show launch details",
                color = c.textSecondary,
                modifier = Modifier.clickable { showTechnical = !showTechnical }.padding(vertical = 16.dp),
            )
            if (showTechnical) ProgramDetailCard(described)
            Spacer(Modifier.height(8.dp))
            SectionLabel(text = "This game")
            Spacer(Modifier.height(12.dp))
            SectionCard(modifier = Modifier.fillMaxWidth()) {
                Column {
                    SwitchRow(
                        label = "Vulkan renderer",
                        description = "Use Vulkan for this game when the title supports it",
                        checked = vulkan,
                        icon = VexaGlyph.Cube,
                        onCheckedChange = {
                            vulkan = it
                            VexaPrefs.updateVulkanFor(programId, it)
                        },
                    )
                    SwitchRow(
                        label = "On-screen gamepad",
                        description = "Show the touch pad for this game",
                        checked = pad,
                        icon = VexaGlyph.Gamepad,
                        onCheckedChange = {
                            pad = it
                            VexaPrefs.updatePadFor(programId, it)
                        },
                    )
                    SwitchRow(
                        label = "VSync off",
                        description = if (platform == "Windows") "Frames don't wait for the screen"
                        else "Frames don't wait for the screen · OpenGL games",
                        checked = uncapped,
                        icon = VexaGlyph.Activity,
                        onCheckedChange = {
                            uncapped = it
                            VexaPrefs.updateUncappedFor(programId, it)
                        },
                    )
                    if (platform == "Windows") {
                        SwitchRow(
                            label = "Gamepad as keyboard and mouse",
                            description = "For games without controller support · applies on next launch",
                            checked = padKeys,
                            icon = VexaGlyph.Gamepad,
                            onCheckedChange = {
                                padKeys = it
                                VexaPrefs.updatePadKeysFor(programId, it)
                            },
                        )
                        if (!isEpic) SwitchRow(
                            label = "Steam client",
                            description = "Many Steam games need it · without it they start faster and offline · applies on next launch",
                            checked = steamClient,
                            icon = VexaGlyph.Cube,
                            onCheckedChange = {
                                steamClient = it
                                VexaPrefs.updateSteamClientFor(programId, it)
                            },
                        )
                        SwitchRow(
                            label = "Direct display (experimental)",
                            description = "The game's windows and input skip the X server · applies on next launch",
                            checked = wineDriver,
                            icon = VexaGlyph.Cube,
                            onCheckedChange = {
                                wineDriver = it
                                VexaPrefs.updateWineDriverFor(programId, it)
                            },
                        )
                        SwitchRow(
                            label = "DXVK details",
                            description = "GPU load and shader compilation in DXVK games · applies on next launch",
                            checked = detailedHud,
                            icon = VexaGlyph.Activity,
                            onCheckedChange = {
                                detailedHud = it
                                VexaPrefs.updateDetailedDxvkHudFor(programId, it)
                            },
                        )
                    }
                    if (appId != null && platform != "Windows" && canStart) {
                        com.critical.vexaemulator.ui.SettingRow(
                            label = "Steam Cloud saves",
                            description = if (sessionActive) "Close the game to choose a save"
                            else "See the saves here and in the cloud, and choose one",
                            icon = VexaGlyph.Cube,
                            onClick = if (sessionActive) null else {
                                { context.startActivity(Intent(context, CloudSavesActivity::class.java)
                                    .putExtra(CloudSavesActivity.EXTRA_APP_ID, appId)) }
                            },
                        ) { VexaIcon(VexaGlyph.ChevronRight, tint = c.textSecondary, size = 16.dp) }
                    }
                    SwitchRow(
                        label = "Stretch to screen",
                        description = "Fill the display instead of keeping the game's aspect",
                        checked = stretch,
                        icon = VexaGlyph.Expand,
                        onCheckedChange = {
                            stretch = it
                            VexaPrefs.updateStretchFor(programId, it)
                        },
                    )
                }
            }
        }
        Column(
            Modifier
                .align(androidx.compose.ui.Alignment.BottomCenter)
                .heightIn(max = actionMaxHeight)
                .onSizeChanged { actionHeight = it.height }
                .verticalScroll(rememberScrollState())
                .fillMaxWidth()
                .background(c.bgBase)
                .navigationBarsPadding()
                .padding(horizontal = 20.dp, vertical = 12.dp),
        ) {
            if (appId != null && progress != null) {
                DownloadStatusBar(
                    appId = appId,
                    title = details?.name ?: program.title,
                    progress = progress,
                    onPauseResume = { SteamLibrary.toggleDownloadPause(appId) },
                    onCancel = { SteamLibrary.cancelInstall(appId) },
                )
                Spacer(Modifier.height(10.dp))
            }
            GameStatusLabel(status)
            Spacer(Modifier.height(8.dp))
            status.issue?.let { issue ->
                Text(issue.explanation, color = c.textPrimary)
                Spacer(Modifier.height(8.dp))
                if (issue.signIn) {
                    SecondaryButton("Check Steam account", {
                        context.startActivity(Intent(context, AccountActivity::class.java))
                    }, Modifier.fillMaxWidth())
                }
                if (issue.downloadBuild != null && progress == null) {
                    SecondaryButton(if (retrying) "Preparing download…" else "Retry download", {
                        retrying = true
                        appId?.let { id -> scope.launch {
                            try {
                                SteamLibrary.retryInstall(context, id, SteamBuild.valueOf(issue.downloadBuild))
                            } finally { retrying = false }
                        } }
                    }, Modifier.fillMaxWidth(), enabled = !retrying)
                }
                if (issue.downloadBuild == null) SecondaryButton("Review game settings", {
                    scope.launch { detailsScroll.animateScrollTo(detailsScroll.maxValue) }
                }, Modifier.fillMaxWidth())
                SecondaryButton("Show logs", {
                    context.startActivity(Intent(context, LogsActivity::class.java))
                }, Modifier.fillMaxWidth())
                Spacer(Modifier.height(8.dp))
            }
            when {
                sessionActive -> VexaButton(
                    text = "Return to game",
                    onClick = { context.startActivity(Intent(context, GameActivity::class.java)
                        .putExtra(GameActivity.EXTRA_PROGRAM_ID, launch?.id ?: program.id)
                        .addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or Intent.FLAG_ACTIVITY_SINGLE_TOP)) },
                    modifier = Modifier.fillMaxWidth(),
                )
                canStart && progress == null -> VexaButton(
                    text = if (status.issue != null) "Try launching again" else "Play ${details?.name ?: program.title}",
                    icon = VexaGlyph.Play,
                    onClick = { launch?.let(onStart) },
                    modifier = Modifier.fillMaxWidth(),
                )
            }
            if (!sessionActive && appId != null && progress == null) {
                val variants = GuestCatalog.userPrograms.filter { it.steamAppId == appId.toString() && it.id != launch?.id && it.fileName.isNotBlank() }
                variants.forEach { variant ->
                    Spacer(Modifier.height(8.dp))
                    SecondaryButton("Play ${variant.system?.replaceFirstChar { it.uppercase() } ?: "other"} build", { onStart(variant) }, Modifier.fillMaxWidth())
                }
                val detailsKnown = listed?.detailsReady == true
                val linuxAvailable = !installedLinux && (!detailsKnown || listed?.linuxAvailable == true)
                val windowsAvailable = !installedWindows && (!detailsKnown || listed?.windowsAvailable == true)
                if (canDownload && (linuxAvailable || windowsAvailable)) {
                    Spacer(Modifier.height(8.dp))
                    DownloadBuildRow(linuxAvailable, windowsAvailable) { build -> SteamLibrary.install(context, appId, build) }
                }
            }
        }
    }
}

@Composable
private fun DownloadBuildRow(
    linuxEnabled: Boolean,
    windowsEnabled: Boolean,
    onInstall: (SteamBuild) -> Unit,
) {
    val initial = if (linuxEnabled || !windowsEnabled) SteamBuild.Linux else SteamBuild.Windows
    var selected by remember { mutableStateOf(initial) }
    val current = when {
        selected == SteamBuild.Windows && windowsEnabled -> SteamBuild.Windows
        selected == SteamBuild.Linux && linuxEnabled -> SteamBuild.Linux
        windowsEnabled -> SteamBuild.Windows
        else -> SteamBuild.Linux
    }
    Row(
        Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        VexaButton(
            text = "Download",
            icon = VexaGlyph.Play,
            onClick = { onInstall(current) },
            modifier = Modifier.weight(1f),
        )
        BuildMenu(
            selected = current,
            linuxEnabled = linuxEnabled,
            windowsEnabled = windowsEnabled,
            onSelect = { build ->
                selected = build
                onInstall(build)
            },
        )
    }
}

@Composable
private fun BuildMenu(
    selected: SteamBuild,
    linuxEnabled: Boolean,
    windowsEnabled: Boolean,
    onSelect: (SteamBuild) -> Unit,
) {
    val c = VexaTheme.colors
    var open by remember { mutableStateOf(false) }
    Box {
        Row(
            modifier = Modifier
                .height(56.dp)
                .clip(ButtonShape)
                .background(c.surface2)
                .border(1.dp, c.hairline, ButtonShape)
                .clickable { open = true }
                .padding(horizontal = 14.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                selected.menuLabel,
                style = MaterialTheme.typography.labelLarge.copy(
                    color = c.textPrimary,
                    fontWeight = FontWeight.SemiBold,
                ),
                maxLines = 1,
            )
            Spacer(Modifier.width(6.dp))
            VexaIcon(VexaGlyph.ChevronDown, tint = c.textSecondary, size = 16.dp)
        }
        DropdownMenu(
            expanded = open,
            onDismissRequest = { open = false },
            containerColor = c.bgElevated,
            shape = CardShape,
            border = BorderStroke(1.dp, c.hairline),
        ) {
            BuildMenuItem(SteamBuild.Linux, linuxEnabled, selected == SteamBuild.Linux) {
                open = false
                onSelect(SteamBuild.Linux)
            }
            BuildMenuItem(SteamBuild.Windows, windowsEnabled, selected == SteamBuild.Windows) {
                open = false
                onSelect(SteamBuild.Windows)
            }
        }
    }
}

@Composable
private fun BuildMenuItem(
    build: SteamBuild,
    enabled: Boolean,
    picked: Boolean,
    onClick: () -> Unit,
) {
    val c = VexaTheme.colors
    DropdownMenuItem(
        text = {
            Text(
                build.menuLabel,
                color = when {
                    !enabled -> c.textTertiary
                    picked -> c.plasma
                    else -> c.textPrimary
                },
                fontWeight = if (picked) FontWeight.SemiBold else FontWeight.Normal,
            )
        },
        enabled = enabled,
        onClick = onClick,
    )
}

@Composable
private fun ProgramDetailCard(program: GuestProgram) {
    val c = VexaTheme.colors
    val context = androidx.compose.ui.platform.LocalContext.current
    val path = CustomGuestStore.guestDir(context, program.id).resolve(program.fileName).absolutePath
    PanelSurface(
        modifier = Modifier.fillMaxWidth(),
        color = c.bgBase,
        borderColor = Color.Transparent,
        elevated = false,
    ) {
        AnimatedContent(
            targetState = program,
            transitionSpec = {
                val enter = fadeIn(tween(VexaMotion.MEDIUM)) +
                    slideInVertically(tween(VexaMotion.MEDIUM, easing = VexaMotion.Emphasized)) { it / 8 }
                enter togetherWith fadeOut(tween(VexaMotion.MICRO)) using SizeTransform(clip = false)
            },
            label = "detail",
        ) { shown ->
            val (typeLabel, typeColor) = shown.typeBadge()
            val appId = shown.steamAppId ?: shown.env.firstOrNull { it.startsWith("SteamAppId=") }?.substringAfter("=")
            val platform =
                shown.platformName(
                    File(CustomGuestStore.guestDir(context, shown.id), shown.fileName)
                        .takeIf { shown.fileName.isNotEmpty() },
                )
            Column(modifier = Modifier.padding(vertical = 14.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        text = shown.title,
                        style = MaterialTheme.typography.headlineLarge.copy(color = c.textPrimary),
                        maxLines = 2,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f).padding(end = 12.dp),
                    )
                    TinyPill(typeLabel, typeColor)
                }
                Spacer(Modifier.height(8.dp))
                Text(text = shown.summary, style = MaterialTheme.typography.bodyMedium.copy(color = c.textSecondary))
                Spacer(Modifier.height(14.dp))
                MetadataRow(items = detailMeta(shown, path, appId, platform, c.plasma, c.ultraviolet, c.success))
            }
        }
    }
}

private fun detailMeta(
    program: GuestProgram,
    path: String,
    appId: String?,
    platform: String?,
    argv: Color,
    env: Color,
    ok: Color,
): List<MetaItem> =
    buildList {
        if (program.preinstalled && !program.userAdded) add(MetaItem("preinstalled", ok, VexaGlyph.Check))
        if (program.userAdded) add(MetaItem("added", ok, VexaGlyph.Check))
        platform?.let { add(MetaItem(it, ok, VexaGlyph.Monitor)) }
        add(MetaItem(program.fileName, null, VexaGlyph.Terminal))
        add(MetaItem(program.arch ?: "x86_64", null, VexaGlyph.Cube))
        if (!appId.isNullOrBlank()) add(MetaItem("SteamAppId $appId", argv, VexaGlyph.Activity))
        add(MetaItem(path, null, VexaGlyph.ChevronRight))
        if (program.args.isNotEmpty()) {
            add(MetaItem("argv: ${program.args.joinToString(" ")}", argv, VexaGlyph.ChevronRight))
        }
        program.env.forEach { add(MetaItem("env: $it", env, VexaGlyph.Activity)) }
    }
