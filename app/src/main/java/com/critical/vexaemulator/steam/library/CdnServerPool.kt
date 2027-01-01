package com.critical.vexaemulator.steam.library

/**
 * Spreads requests over the first [width] working servers. Each request goes where it should
 * finish soonest, so a fast server gets more of them. A failing server is left out until every
 * server has failed, which means the network was at fault and all of them get another chance.
 */
internal class CdnServerPool<T>(private val servers: List<T>, private val width: Int = 4) {
    private class Load { var active = 0; var nanosPerByte = 0.0; var failed = false }
    init { require(servers.isNotEmpty()) }
    private val loads = servers.associateWith { Load() }

    /** Every [take] must be followed by one [done] or [failed] or [release]. */
    @Synchronized fun take(): T {
        if (loads.values.all { it.failed }) loads.values.forEach { it.failed = false }
        val usable = servers.filter { !loads.getValue(it).failed }.take(width)
        // An unmeasured server is assumed to be slightly better than the best one, so that it gets tried.
        val best = usable.map { loads.getValue(it).nanosPerByte }.filter { it > 0 }.minOrNull() ?: 1.0
        return usable.minBy { server ->
            val load = loads.getValue(server)
            (load.active + 1) * (load.nanosPerByte.takeIf { it > 0 } ?: (best * 0.9))
        }.also { loads.getValue(it).active++ }
    }
    @Synchronized fun release(server: T) { loads.getValue(server).active-- }
    @Synchronized fun done(server: T, bytes: Int, nanos: Long) {
        val load = loads.getValue(server)
        load.active--
        val sample = nanos.toDouble() / bytes.coerceAtLeast(1)
        load.nanosPerByte = if (load.nanosPerByte == 0.0) sample else load.nanosPerByte * 0.8 + sample * 0.2
    }
    @Synchronized fun failed(server: T) {
        val load = loads.getValue(server)
        load.active--
        load.failed = true
    }
}
