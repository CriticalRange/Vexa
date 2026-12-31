package com.critical.vexaemulator.x11

import android.content.Context
import android.net.ConnectivityManager
import android.net.LinkProperties
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.system.Os
import java.io.File
import java.net.Inet4Address

/** Real Android routes for guest libc when SELinux denies /proc/net/route. */
object GuestNetworkSnapshot {
    private var registered = false

    @Synchronized
    fun prepare(context: Context): String {
        val app = context.applicationContext
        val manager = app.getSystemService(ConnectivityManager::class.java)
        val directory = File(app.filesDir, "network").apply { mkdirs() }
        val target = File(directory, "route")
        fun refresh() = write(manager, target)
        if (!registered) {
            val callback = object : ConnectivityManager.NetworkCallback() {
                override fun onAvailable(network: Network) { runCatching { refresh() } }
                override fun onLost(network: Network) { runCatching { refresh() } }
                override fun onLinkPropertiesChanged(network: Network, properties: LinkProperties) { runCatching { refresh() } }
                override fun onCapabilitiesChanged(network: Network, capabilities: NetworkCapabilities) { runCatching { refresh() } }
            }
            manager.registerNetworkCallback(NetworkRequest.Builder().clearCapabilities()
                .addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build(), callback)
            registered = true
        }
        refresh()
        return "VEXA_NETWORK_ROUTES=${target.path}"
    }

    internal fun formatRouteRow(
        iface: String,
        destination: Inet4Address,
        prefixLength: Int,
        gateway: Inet4Address?,
        type: Int = 1,
    ): String? {
        if (!iface.matches(Regex("[A-Za-z0-9_.:-]{1,15}"))) return null
        if (type != 1) return null // unicast only; never publish unreachable routes
        val prefix = prefixLength.coerceIn(0, 32)
        val mask = if (prefix == 0) 0L else (0xffffffffL shl (32 - prefix)) and 0xffffffffL
        val maskBytes = ByteArray(4) { index -> (mask ushr (24 - index * 8)).toByte() }
        fun hex(bytes: ByteArray) = bytes.reversed().joinToString("") { "%02X".format(it.toInt() and 255) }
        val nextHop = gateway?.address ?: ByteArray(4)
        val flags = if (nextHop.any { it != 0.toByte() }) "0003" else "0001"
        // LinkProperties exposes no route metric; zero means unspecified.
        return "$iface\t${hex(destination.address)}\t${hex(nextHop)}\t$flags\t0\t0\t0\t${hex(maskBytes)}\t0\t0\t0"
    }

    internal fun formatRouteTable(rows: Iterable<String>): String {
        val unique = rows.toCollection(linkedSetOf())
        return "Iface\tDestination\tGateway\tFlags\tRefCnt\tUse\tMetric\tMask\tMTU\tWindow\tIRTT\n" +
            unique.joinToString("\n", postfix = if (unique.isEmpty()) "" else "\n")
    }

    @Synchronized
    private fun write(manager: ConnectivityManager, target: File) {
        val rows = linkedSetOf<String>()
        @Suppress("DEPRECATION")
        for (network in manager.allNetworks) {
            val capabilities = manager.getNetworkCapabilities(network) ?: continue
            if (!capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)) continue
            val properties = manager.getLinkProperties(network) ?: continue
            val name = properties.interfaceName ?: continue
            for (route in properties.routes) {
                val destination = route.destination.address as? Inet4Address ?: continue
                val row = formatRouteRow(
                    iface = name,
                    destination = destination,
                    prefixLength = route.destination.prefixLength,
                    gateway = route.gateway as? Inet4Address,
                    type = route.type,
                ) ?: continue
                rows += row
            }
        }
        val temporary = File(target.parentFile, "route.tmp")
        temporary.writeText(formatRouteTable(rows))
        Os.chmod(temporary.path, 384)
        Os.rename(temporary.path, target.path)
    }
}
