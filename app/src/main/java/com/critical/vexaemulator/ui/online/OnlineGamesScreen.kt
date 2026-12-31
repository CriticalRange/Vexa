package com.critical.vexaemulator.ui.online
import com.critical.vexaemulator.ui.currentGameStatus
import com.critical.vexaemulator.ui.GameStatusLabel
import com.critical.vexaemulator.guest.GuestCatalog
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.critical.vexaemulator.steam.SteamLink
import com.critical.vexaemulator.steam.SteamUiState
import com.critical.vexaemulator.steam.library.CatalogKind
import com.critical.vexaemulator.steam.library.OnlineGame
import com.critical.vexaemulator.steam.library.SteamLibrary
import com.critical.vexaemulator.ui.SecondaryButton
import com.critical.vexaemulator.ui.SectionCard
import com.critical.vexaemulator.ui.TinyPill
import com.critical.vexaemulator.ui.theme.VexaTheme
import kotlinx.coroutines.launch
@Composable
fun OnlineGamesScreen(
    kind: CatalogKind,
    columns: Int,
    modifier: Modifier = Modifier,
    gridState: LazyGridState? = null,
    reloadKey: Int = 0,
    bottom: androidx.compose.ui.unit.Dp = 20.dp,
) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val library by SteamLibrary.state.collectAsState()
    val steamState by SteamLink.state.collectAsState()
    val accountId = (steamState as? SteamUiState.SignedIn)?.steamId
    LaunchedEffect(kind, reloadKey, accountId) {
        SteamLibrary.refresh(context, kind, force = kind == CatalogKind.Owned)
    }
    val retry: () -> Unit = { scope.launch { SteamLibrary.refresh(context, kind, force = true) } }
    val loadMore: () -> Unit = { scope.launch { SteamLibrary.loadMore(context) } }
    OwnedGameGrid(
        library = library,
        kind = kind,
        columns = columns,
        gridState = gridState ?: androidx.compose.foundation.lazy.grid.rememberLazyGridState(),
        bottom = bottom,
        onOpen = { openProgram(context, it) },
        onRetry = retry,
        onLoadMore = loadMore,
        modifier = modifier,
    )
}

@Composable
private fun OwnedGameGrid(
    library: com.critical.vexaemulator.steam.library.OnlineLibraryState,
    kind: CatalogKind,
    columns: Int,
    gridState: LazyGridState,
    bottom: androidx.compose.ui.unit.Dp,
    onOpen: (OnlineGame) -> Unit,
    onRetry: () -> Unit,
    onLoadMore: () -> Unit,
    modifier: Modifier = Modifier,
) {
    LazyVerticalGrid(
        columns = GridCells.Fixed(columns.coerceAtLeast(1)),
        state = gridState,
        modifier = modifier.fillMaxSize().navigationBarsPadding(),
        contentPadding = PaddingValues(bottom = bottom),
        horizontalArrangement = Arrangement.spacedBy(10.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        item(span = { GridItemSpan(maxLineSpan) }) {
            CatalogNotices(library, kind, onRetry)
        }
        items(library.games, key = { it.appId }) { game ->
            GameRow(
                game = game,
                onOpen = { onOpen(game) },
                modifier = Modifier.fillMaxWidth(),
                grid = columns > 1,
            )
        }
        if (library.canLoadMore) {
            item(span = { GridItemSpan(maxLineSpan) }) {
                SecondaryButton(
                    text = if (library.loading) "Loading" else "Load more",
                    onClick = onLoadMore,
                    enabled = !library.loading,
                    modifier = Modifier.fillMaxWidth(),
                )
            }
        }
    }
}

@Composable
private fun CatalogNotices(
    library: com.critical.vexaemulator.steam.library.OnlineLibraryState,
    kind: CatalogKind,
    onRetry: () -> Unit,
) {
    val colors = VexaTheme.colors
    val context = LocalContext.current
    Column(Modifier.fillMaxWidth()) {
        if (library.loading) {
            Spacer(Modifier.height(10.dp))
            LinearProgressIndicator(
                modifier = Modifier.fillMaxWidth(),
                color = colors.plasma,
                trackColor = colors.surface3,
            )
            Text(library.phase, color = colors.textSecondary)
        }
        if (library.connectionProblem && !library.loading) {
            Column(
                Modifier.fillMaxWidth().padding(vertical = 48.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center,
            ) {
                Text(
                    "Steam",
                    style = androidx.compose.material3.MaterialTheme.typography.headlineMedium,
                    color = colors.textPrimary,
                )
                Spacer(Modifier.height(12.dp))
                Text(
                    library.message,
                    color = colors.textSecondary,
                    textAlign = androidx.compose.ui.text.style.TextAlign.Center,
                    modifier = Modifier.padding(horizontal = 24.dp),
                )
                Spacer(Modifier.height(20.dp))
                com.critical.vexaemulator.ui.VexaButton(
                    text = "Try again",
                    icon = null,
                    onClick = onRetry,
                )
            }
        }
        if (library.message.isNotBlank() && !library.connectionProblem) {
            Spacer(Modifier.height(10.dp))
            Text(library.message, color = colors.textSecondary)
            if (!library.loading) {
                SecondaryButton("Refresh library", onRetry, Modifier.fillMaxWidth())
            }
        }
        if (library.games.isEmpty() && !library.loading && !library.connectionProblem) {
            Spacer(Modifier.height(10.dp))
            Text(
                when {
                    library.signedOut -> "Sign in to Steam to see your games."
                    kind == CatalogKind.Owned -> "No owned games to show."
                    else -> "No games on this page."
                },
                color = colors.textTertiary,
            )
            if (library.signedOut) {
                SecondaryButton("Sign in to Steam", {
                    context.startActivity(android.content.Intent(context, com.critical.vexaemulator.AccountActivity::class.java))
                }, Modifier.fillMaxWidth())
            }
        } else if (library.games.isNotEmpty()) {
            Spacer(Modifier.height(10.dp))
        }
    }
}
private fun openProgram(context: android.content.Context, game: OnlineGame) {
    val id = "steam-${game.appId}"
    val intent = android.content.Intent(context, com.critical.vexaemulator.ProgramActivity::class.java)
    if (com.critical.vexaemulator.guest.GuestCatalog.find(id) != null) {
        intent.putExtra(com.critical.vexaemulator.ProgramActivity.EXTRA_PROGRAM_ID, id)
    } else {
        intent.putExtra(com.critical.vexaemulator.ProgramActivity.EXTRA_APP_ID, game.appId)
    }
    context.startActivity(intent)
}

@Composable
private fun GameRow(
    game: OnlineGame,
    onOpen: () -> Unit,
    modifier: Modifier = Modifier,
    grid: Boolean = false,
) {
    val colors = VexaTheme.colors
    SectionCard(modifier.fillMaxWidth().clickable(onClick = onOpen)) {
        Column(Modifier.fillMaxWidth().padding(12.dp)) {
            HeaderImage(game.appId, grid)
            Spacer(Modifier.height(10.dp))
            Text(game.name, color = colors.textPrimary, fontWeight = FontWeight.SemiBold)
            if (game.genre.isNotBlank()) {
                Spacer(Modifier.height(4.dp))
                Text(
                    game.genre,
                    color = colors.textTertiary,
                    modifier = Modifier.fillMaxWidth(),
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            Spacer(Modifier.height(8.dp))
            val ready = game.installed ||
                GuestCatalog.find("steam-${game.appId}")?.fileName?.isNotBlank() == true ||
                GuestCatalog.userPrograms.any { it.steamAppId == game.appId.toString() && it.fileName.isNotBlank() }
            GameStatusLabel(currentGameStatus("steam-${game.appId}", ready = ready,
                owned = game.owned, detailsKnown = game.detailsReady, installable = game.installable))
        }
    }
}
private fun availabilityText(game: OnlineGame): String = when {
    game.linuxAvailable && game.windowsAvailable -> "Linux and Windows builds"
    game.windowsAvailable -> "Windows version available!"
    else -> "Linux version available!"
}

private fun statusText(game: OnlineGame): String = when {
    !game.owned -> "Not owned"
    game.installed -> "Installed"
    !game.detailsReady -> "Download availability not checked"
    game.installable -> availabilityText(game)
    else -> "No downloadable depot yet"
}
@Composable
private fun HeaderImage(appId: Int, grid: Boolean) {
    val colors = VexaTheme.colors
    val bitmap = com.critical.vexaemulator.ui.rememberSteamImage(listOf(
        "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/$appId/hero_capsule.jpg",
        "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/$appId/header.jpg",
    ))
    val image = remember(bitmap) { bitmap?.asImageBitmap() }
    // Every grid cell uses the vertical capsule frame. Odd files sit inside it.
    val frame = if (grid) {
        Modifier.fillMaxWidth().aspectRatio(748f / 896f).clip(RoundedCornerShape(8.dp))
    } else {
        Modifier.fillMaxWidth().height(130.dp).clip(RoundedCornerShape(8.dp))
    }
    if (image != null) {
        Image(
            bitmap = image,
            contentDescription = null,
            modifier = frame,
            contentScale = if (grid) ContentScale.Fit else ContentScale.Crop,
        )
    } else {
        Canvas(frame) {
            drawRect(colors.surface3)
            drawRect(
                color = colors.plasma.copy(alpha = 0.35f),
                topLeft = Offset(size.width * 0.2f, size.height * 0.35f),
                size = Size(size.width * 0.6f, size.height * 0.12f),
            )
        }
    }
}
