package com.critical.vexaemulator.runtime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class WorkerLaunchStateTest {
    private val request = LaunchRequest("game", "rootfs", "host", "guest", "cwd", "logs")

    @Test
    fun deathBeforeConnectionFailsOnceAndAllowsFreshLaunch() {
        val state = WorkerLaunchState()
        assertTrue(state.queue(request))
        assertFalse(state.queue(request.copy(executablePath = "another game")))
        assertTrue(state.disconnected())
        assertNull(state.takePending())
        assertFalse(state.disconnected())
        assertTrue(state.queue(request))
    }

    @Test
    fun submittedLaunchIsNeverReplayedAfterDeath() {
        val state = WorkerLaunchState()
        state.queue(request)
        assertEquals(request, state.takePending())
        state.submitted()
        assertFalse(state.queue(request))
        assertTrue(state.disconnected())
        assertNull(state.takePending())
        assertFalse(state.inFlight)
    }

    @Test
    fun stopBeforeConnectionCancelsLaunchAndCompletionDoesNotFailAgain() {
        val state = WorkerLaunchState()
        state.queue(request)
        state.cancelPending()
        assertNull(state.takePending())
        assertFalse(state.disconnected())
        state.submitted()
        state.completed()
        assertFalse(state.disconnected())
    }
}
