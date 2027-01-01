package com.critical.vexaemulator

import com.critical.vexaemulator.ui.currentGameStatus
import com.critical.vexaemulator.ui.GameStatusLabel
import com.critical.vexaemulator.state.GameStatuses
import com.critical.vexaemulator.ui.SecondaryButton
import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.runtime.key
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.pulltorefresh.PullToRefreshDefaults.Indicator
import androidx.compose.material3.pulltorefresh.pullToRefresh
import androidx.compose.material3.pulltorefresh.rememberPullToRefreshState
import androidx.compose.material3.ripple
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.critical.vexaemulator.guest.CustomGuestStore
import com.critical.vexaemulator.guest.GuestCatalog
import com.critical.vexaemulator.guest.GuestProgram
import com.critical.vexaemulator.steam.SteamLink
import com.critical.vexaemulator.steam.SteamPersona
import com.critical.vexaemulator.steam.SteamPersonaCache
import com.critical.vexaemulator.steam.SteamUiState
import com.critical.vexaemulator.steam.library.CatalogKind
import com.critical.vexaemulator.steam.library.SteamLibrary
import com.critical.vexaemulator.ui.BrandLogo
import com.critical.vexaemulator.ui.DownloadStatusBar
import com.critical.vexaemulator.ui.GhostButton
import com.critical.vexaemulator.ui.LogoSize
import com.critical.vexaemulator.ui.VexaGlyph
import com.critical.vexaemulator.ui.VexaIcon
import com.critical.vexaemulator.ui.VexaIconButton
import com.critical.vexaemulator.ui.VexaPrefs
import com.critical.vexaemulator.ui.online.OnlineGamesScreen
import com.critical.vexaemulator.ui.pressScale
import com.critical.vexaemulator.ui.rememberHaptics
import com.critical.vexaemulator.ui.rememberSteamDetails
import com.critical.vexaemulator.ui.rememberSteamImage
import com.critical.vexaemulator.ui.theme.PillShape
import com.critical.vexaemulator.ui.theme.TileShape
import com.critical.vexaemulator.ui.theme.VexaEmulatorTheme
import com.critical.vexaemulator.ui.theme.VexaTheme
import com.critical.vexaemulator.ui.theme.resolveDark
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.coroutines.coroutineContext

class MainActivity : ComponentActivity() {
    private var resumeGeneration by mutableIntStateOf(0)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        VexaPrefs.init(this)
        enableEdgeToEdge()
        setContent {
            VexaEmulatorTheme(darkTheme = VexaPrefs.themeMode.resolveDark()) {
                LauncherScreen(resumeGeneration = resumeGeneration)
            }
        }
    }

    override fun onResume() {
        super.onResume()
        CustomGuestStore.load(this)
        resumeGeneration++
    }
}

private enum class LibraryFilter { Local, Owned, All }

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun LauncherScreen(resumeGeneration: Int) {
    val c = VexaTheme.colors
    val context = LocalContext.current
    var libraryTick by remember { mutableIntStateOf(0) }
    val library by SteamLibrary.state.collectAsState()
    val gameStates by GameStatuses.state.collectAsState()
    val downloadFailures = gameStates.filter { (id, status) ->
        status.issue?.downloadBuild != null && id.removePrefix("steam-").toIntOrNull() !in library.downloads
    }
    val programs = remember(libraryTick, resumeGeneration, library.games, library.downloads.keys) {
        GuestCatalog.listed(context.filesDir).sortedByDescending { it.preinstalled && !it.userAdded }
    }
    var filter by rememberSaveable { mutableStateOf(LibraryFilter.Local) }
    val layoutColumns = VexaPrefs.libraryColumns
    val scope = rememberCoroutineScope()
    var refreshing by remember { mutableStateOf(false) }
    val pullState = rememberPullToRefreshState()
    val localScroll = rememberLazyGridState()
    val allScroll = rememberLazyGridState()
    val ownedGrid = rememberLazyGridState()
    var refreshJob by remember { mutableStateOf<Job?>(null) }
    var ownedSelection by remember { mutableIntStateOf(0) }
    LaunchedEffect(filter) {
        refreshJob?.cancel()
        refreshJob = null
        refreshing = false
    }

    var downloadHeight by remember { mutableIntStateOf(0) }
    val density = LocalDensity.current
    val listBottom = if (library.downloads.isEmpty() && downloadFailures.isEmpty()) 20.dp else with(density) { downloadHeight.toDp() } + 12.dp
    BoxWithConstraints(Modifier.fillMaxSize().background(c.bgBase).imePadding()) {
        val downloadMaxHeight = maxHeight * 0.4f
        Column(
            Modifier
                .fillMaxSize()
                .statusBarsPadding()
                .padding(horizontal = 20.dp)
                .padding(top = 2.dp),
        ) {
            HomeHeader()
            Spacer(Modifier.height(12.dp))
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                GhostButton("Local", { filter = LibraryFilter.Local }, Modifier.weight(1f), active = filter == LibraryFilter.Local)
                GhostButton(
                    "Owned",
                    {
                        filter = LibraryFilter.Owned
                        ownedSelection++
                    },
                    Modifier.weight(1f),
                    active = filter == LibraryFilter.Owned,
                )
                GhostButton("All", { filter = LibraryFilter.All }, Modifier.weight(1f), active = filter == LibraryFilter.All)
            }
            Spacer(Modifier.height(16.dp))
            Row(verticalAlignment = Alignment.CenterVertically) {
                VexaIconButton(
                    VexaGlyph.Plus,
                    contentDescription = "Add game",
                    tint = c.onAccent,
                    container = c.plasma,
                    onClick = { context.startActivity(Intent(context, AddGameActivity::class.java)) },
                )
                Spacer(Modifier.weight(1f))
                LibraryLayoutToggle(
                    columns = layoutColumns,
                    onColumns = { VexaPrefs.updateLibraryColumns(it) },
                )
            }
            Spacer(Modifier.height(12.dp))
            // Material's default threshold is 80.dp and the drag is halved, so the
            // spinner is already on screen before a release counts as a refresh.
            val refreshDistance = 40.dp
            Box(
                Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .pullToRefresh(
                        isRefreshing = refreshing,
                        state = pullState,
                        threshold = refreshDistance,
                        onRefresh = {
                            val previous = refreshJob
                            refreshing = true
                            val job = scope.launch(start = CoroutineStart.LAZY) {
                                try {
                                    when (filter) {
                                        LibraryFilter.Local -> {
                                            withContext(Dispatchers.IO) { CustomGuestStore.load(context) }
                                            libraryTick++
                                        }
                                        LibraryFilter.Owned -> {
                                            SteamLibrary.refresh(context, CatalogKind.Owned, force = true)
                                        }
                                        LibraryFilter.All -> {
                                            SteamLibrary.refresh(context, CatalogKind.All, force = true)
                                        }
                                    }
                                } finally {
                                    if (refreshJob === coroutineContext[Job]) refreshing = false
                                }
                            }
                            refreshJob = job
                            previous?.cancel()
                            job.start()
                        },
                    ),
            ) {
                when (filter) {
                    LibraryFilter.Owned -> OnlineGamesScreen(
                        kind = CatalogKind.Owned,
                        columns = layoutColumns,
                        gridState = ownedGrid,
                        bottom = listBottom,
                        reloadKey = ownedSelection,
                        modifier = Modifier.fillMaxSize(),
                    )
                    LibraryFilter.All -> OnlineGamesScreen(
                        kind = CatalogKind.All,
                        columns = layoutColumns,
                        gridState = allScroll,
                        bottom = listBottom,
                        modifier = Modifier.fillMaxSize(),
                    )
                    LibraryFilter.Local -> LocalLibrary(
                        programs = programs,
                        columns = layoutColumns,
                        selectedId = VexaPrefs.lastProgram,
                        scrollState = localScroll,
                        bottom = listBottom,
                        onOpen = { program ->
                            VexaPrefs.updateLastProgram(program.id)
                            context.startActivity(
                                Intent(context, ProgramActivity::class.java)
                                    .putExtra(ProgramActivity.EXTRA_PROGRAM_ID, program.id),
                            )
                        },
                    )
                }
                Indicator(
                    modifier = Modifier.align(Alignment.TopCenter),
                    isRefreshing = refreshing,
                    state = pullState,
                    containerColor = c.surface2,
                    color = c.plasma,
                    maxDistance = refreshDistance,
                )
            }
        }
        if (library.downloads.isNotEmpty() || downloadFailures.isNotEmpty()) {
            Column(
                Modifier
                    .align(Alignment.BottomCenter)
                    .fillMaxWidth()
                    .background(c.bgBase)
                    .heightIn(max = downloadMaxHeight)
                    .onSizeChanged { downloadHeight = it.height }
                    .verticalScroll(rememberScrollState())
                    .navigationBarsPadding()
                    .padding(horizontal = 20.dp, vertical = 8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                library.downloads.forEach { (appId, progress) ->
                    val title = library.games.find { it.appId == appId }?.name
                        ?: GuestCatalog.find("steam-$appId")?.title
                        ?: GuestCatalog.userPrograms.firstOrNull { it.steamAppId == appId.toString() }?.title
                        ?: "App $appId"
                    key(appId) {
                        DownloadStatusBar(
                            appId = appId,
                            title = title,
                            progress = progress,
                            onPauseResume = { SteamLibrary.toggleDownloadPause(appId) },
                            onCancel = { SteamLibrary.cancelInstall(appId) },
                        )
                    }
                }
                downloadFailures.forEach { (id, status) ->
                    key("failure-$id") {
                        val appId = id.removePrefix("steam-").toIntOrNull()
                        val title = library.games.find { it.appId == appId }?.name ?: id
                        Column(Modifier.fillMaxWidth().padding(12.dp)) {
                            Text(title, color = c.textPrimary, style = MaterialTheme.typography.titleSmall)
                            GameStatusLabel(status)
                            Text(status.issue!!.explanation, color = c.textSecondary)
                            SecondaryButton("Review and retry", {
                                context.startActivity(Intent(context, ProgramActivity::class.java)
                                    .putExtra(ProgramActivity.EXTRA_APP_ID, appId ?: 0))
                            }, Modifier.fillMaxWidth())
                            GhostButton("Dismiss", { GameStatuses.clear(id) }, Modifier.fillMaxWidth())
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun HomeHeader() {
    val context = LocalContext.current
    BoxWithConstraints(Modifier.fillMaxWidth().height(64.dp)) {
        val actionsWidth = 48.dp + 8.dp + 48.dp
        val side = maxOf(64.dp, actionsWidth)
        val chipMax = (maxWidth - side * 2 - 12.dp).coerceAtLeast(0.dp)
        BrandLogo(size = LogoSize.Header, modifier = Modifier.align(Alignment.CenterStart))
        AccountChip(
            onClick = { context.startActivity(Intent(context, AccountActivity::class.java)) },
            modifier = Modifier.align(Alignment.Center).widthIn(max = minOf(180.dp, chipMax)),
        )
        Row(Modifier.align(Alignment.CenterEnd), verticalAlignment = Alignment.CenterVertically) {
            VexaIconButton(
                VexaGlyph.Logs,
                contentDescription = "Logs",
                onClick = { context.startActivity(Intent(context, LogsActivity::class.java)) },
            )
            Spacer(Modifier.width(8.dp))
            VexaIconButton(
                VexaGlyph.Settings,
                contentDescription = "Settings",
                onClick = { context.startActivity(Intent(context, SettingsActivity::class.java)) },
            )
        }
    }
}

@Composable
private fun AccountChip(onClick: () -> Unit, modifier: Modifier = Modifier) {
    val c = VexaTheme.colors
    val context = LocalContext.current
    val steam by SteamLink.state.collectAsState()
    LaunchedEffect(Unit) { SteamLink.restore(context) }
    val signed = steam as? SteamUiState.SignedIn
    var persona by remember { mutableStateOf<SteamPersona?>(null) }
    LaunchedEffect(signed?.steamId) {
        val id = signed?.steamId
        persona = if (id.isNullOrBlank()) null else {
            SteamPersonaCache.cached(id) ?: withContext(Dispatchers.IO) { SteamPersonaCache.load(id) }
        }
    }
    val label = when {
        signed == null -> "Sign in"
        !persona?.name.isNullOrBlank() -> persona?.name.orEmpty()
        else -> signed.accountName
    }
    val initials = label.filter { it.isLetterOrDigit() }.take(2).uppercase().ifBlank { "?" }
    val source = remember { MutableInteractionSource() }
    Row(
        modifier
            .clip(PillShape)
            .background(c.surface2)
            .border(1.dp, c.hairline, PillShape)
            .widthIn(max = 180.dp)
            .clickable(source, ripple(color = c.plasma), onClick = onClick)
            .padding(start = 4.dp, end = 12.dp, top = 4.dp, bottom = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(
            Modifier.size(28.dp).clip(CircleShape).background(c.surface3),
            contentAlignment = Alignment.Center,
        ) {
            val avatar = persona?.avatar
            if (avatar != null) {
                Image(avatar.asImageBitmap(), contentDescription = label, contentScale = ContentScale.Crop, modifier = Modifier.fillMaxSize())
            } else {
                Text(initials, style = MaterialTheme.typography.labelSmall, color = c.textPrimary)
            }
        }
        Spacer(Modifier.width(8.dp))
        Text(
            label,
            style = MaterialTheme.typography.labelLarge,
            color = c.textPrimary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
private fun rememberProgramLogo(program: GuestProgram): android.graphics.Bitmap? {
    val details = rememberSteamDetails(program)
    return rememberSteamImage(details?.let { listOf(it.vertical, it.header) }.orEmpty())
}

@Composable
private fun LocalLibrary(
    programs: List<GuestProgram>,
    columns: Int,
    selectedId: String?,
    scrollState: LazyGridState,
    bottom: Dp,
    onOpen: (GuestProgram) -> Unit,
) {
    val c = VexaTheme.colors
    LazyVerticalGrid(
        columns = GridCells.Fixed(columns.coerceIn(1, 3)),
        state = scrollState,
        modifier = Modifier.fillMaxSize().navigationBarsPadding(),
        contentPadding = PaddingValues(bottom = bottom),
        horizontalArrangement = Arrangement.spacedBy(10.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        if (programs.isEmpty()) {
            item(span = { GridItemSpan(maxLineSpan) }) {
                Text("No local games yet. Use + to add a game.", color = c.textSecondary)
            }
        }
        items(programs, key = { it.id }) { program ->
            if (columns > 1) {
                ProgramCard(program, program.id == selectedId, { onOpen(program) }, Modifier.fillMaxWidth())
            } else {
                ProgramRow(program, program.id == selectedId, { onOpen(program) })
            }
        }
    }
}

@Composable
private fun ProgramRow(program: GuestProgram, selected: Boolean, onClick: () -> Unit) {
    val c = VexaTheme.colors
    val haptics = rememberHaptics()
    val source = remember { MutableInteractionSource() }
    val logo = rememberProgramLogo(program)
    val image = remember(logo) { logo?.asImageBitmap() }
    Row(
        Modifier
            .fillMaxWidth()
            .pressScale(source, 0.98f)
            .clip(TileShape)
            .background(if (selected) c.surface2 else c.surface1)
            .border(if (selected) 1.5.dp else 1.dp, if (selected) c.plasma else c.hairline, TileShape)
            .clickable(source, ripple(color = c.plasma)) {
                haptics.tap()
                onClick()
            }
            .padding(10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(
            Modifier.size(48.dp).clip(RoundedCornerShape(10.dp)).background(c.surface3),
            contentAlignment = Alignment.Center,
        ) {
            if (image != null) {
                Image(
                    bitmap = image,
                    contentDescription = program.title,
                    contentScale = ContentScale.Crop,
                    modifier = Modifier.fillMaxSize(),
                )
            } else {
                VexaIcon(program.glyphFallback(), tint = c.textSecondary, size = 20.dp)
            }
        }
        Spacer(Modifier.width(12.dp))
        Column(Modifier.weight(1f)) {
        Text(
            program.title,
            style = MaterialTheme.typography.titleMedium,
            color = if (selected) c.plasma else c.textPrimary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
            GameStatusLabel(currentGameStatus(program.id, program.steamAppId, program.fileName.isNotBlank()))
        }
        if (selected) {
            VexaIcon(VexaGlyph.Check, tint = c.plasma, size = 16.dp, strokeWidth = 2.6f)
        }
    }
}

@Composable
private fun LibraryLayoutToggle(columns: Int, onColumns: (Int) -> Unit) {
    val c = VexaTheme.colors
    val haptics = rememberHaptics()
    Row(
        Modifier
            .clip(PillShape)
            .background(c.surface2)
            .border(1.dp, c.hairline, PillShape)
            .padding(3.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        listOf(1, 2, 3).forEach { count ->
            LayoutModeIcon(
                columns = count,
                selected = columns == count,
                onClick = {
                    if (columns != count) {
                        haptics.tick()
                        onColumns(count)
                    }
                },
            )
        }
    }
}

@Composable
private fun LayoutModeIcon(columns: Int, selected: Boolean, onClick: () -> Unit) {
    val c = VexaTheme.colors
    val source = remember { MutableInteractionSource() }
    val tint = if (selected) c.onAccent else c.textTertiary
    Box(
        Modifier
            .size(48.dp)
            .clip(CircleShape)
            .background(if (selected) c.plasma else Color.Transparent)
            .semantics {
                contentDescription = if (columns == 1) "List" else "$columns columns"
            }
            .clickable(source, ripple(color = c.plasma), onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Canvas(Modifier.size(16.dp)) {
            if (columns == 1) {
                val barH = size.height * 0.14f
                val gap = (size.height - barH * 3f) / 2f
                repeat(3) { i ->
                    drawRoundRect(
                        color = tint,
                        topLeft = Offset(0f, i * (barH + gap)),
                        size = Size(size.width, barH),
                        cornerRadius = CornerRadius(barH / 2f),
                    )
                }
            } else {
                val gap = size.width * 0.12f
                val cell = (size.width - gap * (columns - 1)) / columns
                val rows = 2
                val rowGap = size.height * 0.12f
                val cellH = (size.height - rowGap) / rows
                repeat(columns) { col ->
                    repeat(rows) { row ->
                        drawRoundRect(
                            color = tint,
                            topLeft = Offset(col * (cell + gap), row * (cellH + rowGap)),
                            size = Size(cell, cellH),
                            cornerRadius = CornerRadius(cell * 0.22f),
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun ProgramCard(
    program: GuestProgram,
    selected: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val c = VexaTheme.colors
    val haptics = rememberHaptics()
    val source = remember { MutableInteractionSource() }
    val logo = rememberProgramLogo(program)
    val image = remember(logo) { logo?.asImageBitmap() }
    Column(
        modifier
            .pressScale(source, 0.98f)
            .clip(TileShape)
            .background(if (selected) c.surface2 else c.surface1)
            .border(if (selected) 1.5.dp else 1.dp, if (selected) c.plasma else c.hairline, TileShape)
            .clickable(source, ripple(color = c.plasma)) {
                haptics.tap()
                onClick()
            },
    ) {
        val portrait = logo != null && logo.height > logo.width
        Box(
            Modifier.fillMaxWidth().aspectRatio(if (portrait) 748f / 896f else 1f).background(c.surface3),
            contentAlignment = Alignment.Center,
        ) {
            if (image != null) {
                Image(
                    bitmap = image,
                    contentDescription = program.title,
                    contentScale = ContentScale.Fit,
                    modifier = Modifier.fillMaxSize(),
                )
            } else {
                VexaIcon(program.glyphFallback(), tint = c.textSecondary, size = 28.dp)
            }
        }
        Text(
            program.title,
            style = MaterialTheme.typography.titleSmall,
            color = if (selected) c.plasma else c.textPrimary,
            maxLines = 2,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 10.dp),
        )
        GameStatusLabel(currentGameStatus(program.id, program.steamAppId, program.fileName.isNotBlank()),
            Modifier.padding(start = 10.dp, end = 10.dp, bottom = 10.dp))
    }
}

private fun GuestProgram.glyphFallback(): VexaGlyph = when {
    preinstalled -> VexaGlyph.Gamepad
    else -> VexaGlyph.Terminal
}
