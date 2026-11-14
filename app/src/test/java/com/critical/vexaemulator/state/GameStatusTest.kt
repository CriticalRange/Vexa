package com.critical.vexaemulator.state

import org.junit.Assert.*
import org.junit.Test

class GameStatusTest {
    @Test fun localAndSteamEntriesShareOneKey() {
        assertEquals("steam-42", gameKey("custom-game", "42"))
        assertEquals("local-game", gameKey("local-game", null))
        assertEquals("local-game", gameKey("local-game", "invalid"))
    }
    @Test fun failureDoesNotLeakToAnotherGame() {
        val registry = GameStatusRegistry()
        registry.fail("steam-1", GameIssue("Connection lost", "Windows"))
        assertEquals(GamePhase.Failed, gameStatus(registry.state.value["steam-1"], false).phase)
        assertEquals(GamePhase.Ready, gameStatus(registry.state.value["steam-2"], true).phase)
    }
    @Test fun retryReplacesOldFailureAndPreservesOtherGames() {
        val registry = GameStatusRegistry()
        registry.fail("a", GameIssue("Disk full", "Linux"))
        registry.set("b", GamePhase.Paused)
        registry.set("a", GamePhase.Queued)
        assertNull(registry.state.value["a"]!!.issue)
        assertEquals(GamePhase.Queued, registry.state.value["a"]!!.phase)
        assertEquals(GamePhase.Paused, registry.state.value["b"]!!.phase)
    }
    @Test fun activityCleanupMustPreserveFailure() {
        val registry = GameStatusRegistry()
        registry.fail("a", GameIssue("Launch failed"))
        registry.endSession("a")
        assertEquals(GamePhase.Failed, registry.state.value["a"]!!.phase)
    }
    @Test fun closingAnActiveSessionReturnsToCatalogState() {
        val registry = GameStatusRegistry()
        for (phase in listOf(GamePhase.Starting, GamePhase.Running)) {
            registry.set("a", phase)
            registry.endSession("a")
            assertEquals(GamePhase.Ready, gameStatus(registry.state.value["a"], true).phase)
        }
    }
    @Test fun activeDownloadTakesPriorityOverInstalledCatalog() {
        for (phase in listOf(GamePhase.Queued, GamePhase.Downloading, GamePhase.Paused)) {
            assertEquals(phase, gameStatus(GameStatus(phase), true).phase)
        }
    }
    @Test fun catalogFallbackExplainsUnavailableActions() {
        assertEquals(GamePhase.Ready, gameStatus(null, true, owned = false).phase)
        assertEquals(GamePhase.NotOwned, gameStatus(null, false, owned = false).phase)
        assertEquals(GamePhase.Checking, gameStatus(null, false, detailsKnown = false).phase)
        assertEquals(GamePhase.Available, gameStatus(null, false, installable = true).phase)
        assertEquals(GamePhase.Unavailable, gameStatus(null, false).phase)
    }
    @Test fun cancellationSurvivesActivityCleanupUntilRetry() {
        val registry = GameStatusRegistry()
        registry.set("a", GamePhase.Cancelled)
        registry.endSession("a")
        assertEquals(GamePhase.Cancelled, registry.state.value["a"]!!.phase)
        registry.set("a", GamePhase.Queued)
        assertEquals(GamePhase.Queued, registry.state.value["a"]!!.phase)
    }
}
