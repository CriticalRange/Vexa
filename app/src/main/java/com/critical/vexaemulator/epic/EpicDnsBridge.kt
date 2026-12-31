package com.critical.vexaemulator.epic

import java.net.InetAddress
import java.net.ServerSocket
import java.util.UUID
import java.util.concurrent.Executors

/** Guest glibc has no Android netd integration; resolve through Android's active VPN/network. */
object EpicDnsBridge {
    private var endpoint: String? = null
    @Synchronized fun start(): String {
        endpoint?.let { return it }
        val token = UUID.randomUUID().toString().replace("-", "")
        val server = ServerSocket(0, 8, InetAddress.getByName("127.0.0.1"))
        val workers = Executors.newFixedThreadPool(4) { job -> Thread(job, "epic-dns-query").apply { isDaemon = true } }
        Thread({
            while (!server.isClosed) {
                val client = runCatching { server.accept() }.getOrNull() ?: break
                workers.execute {
                    client.use { socket ->
                        runCatching {
                            socket.soTimeout = 5000
                            val input = socket.getInputStream()
                            val line = StringBuilder()
                            while (line.length < 320) {
                                val value = input.read()
                                if (value < 0 || value == 10) break
                                line.append(value.toChar())
                            }
                            val fields = line.toString().split(' ', limit = 2)
                            require(fields.size == 2 && fields[0] == token)
                            val host = fields[1]
                            require(host.length <= 253 && host.matches(Regex("[A-Za-z0-9_.-]+")))
                            val addresses = InetAddress.getAllByName(host).mapNotNull { it.hostAddress }
                            check(addresses.isNotEmpty())
                            socket.getOutputStream().write((addresses.joinToString(",") + "\n").toByteArray())
                        }.onFailure { runCatching { socket.getOutputStream().write("ERROR\n".toByteArray()) } }
                    }
                }
            }
        }, "epic-dns").apply { isDaemon = true; start() }
        return "${server.localPort}:$token".also { endpoint = it }
    }
}
