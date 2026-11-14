package com.critical.vexaemulator.runtime

/** A submitted guest must never be replayed after an uncertain IPC failure. */
internal class WorkerLaunchState {
    var pending: LaunchRequest? = null
        private set
    var inFlight = false
        private set

    fun queue(request: LaunchRequest): Boolean {
        if (pending != null || inFlight) return false
        pending = request
        return true
    }

    fun takePending(): LaunchRequest? = pending.also { pending = null }

    fun submitted() {
        inFlight = true
    }

    fun completed() {
        inFlight = false
    }

    fun cancelPending() {
        pending = null
    }

    fun disconnected(): Boolean {
        val needsResult = pending != null || inFlight
        pending = null
        inFlight = false
        return needsResult
    }
}
