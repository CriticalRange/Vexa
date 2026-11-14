package com.critical.vexaemulator.steam.library

/** Keep a successful endpoint; concurrent failures of the same endpoint advance once. */
internal class CdnServerPool<T>(private val servers: List<T>) {
    init { require(servers.isNotEmpty()) }
    private var index = 0
    @Synchronized fun current(): T = servers[index]
    @Synchronized fun failed(server: T) {
        if (servers[index] == server) index = (index + 1) % servers.size
    }
}
