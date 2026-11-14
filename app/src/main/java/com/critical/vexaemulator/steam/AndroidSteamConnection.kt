package com.critical.vexaemulator.steam

import `in`.dragonbra.javasteam.networking.steam3.Connection
import `in`.dragonbra.javasteam.networking.steam3.NetMsgEventArgs
import `in`.dragonbra.javasteam.networking.steam3.ProtocolTypes
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import okio.ByteString.Companion.toByteString
import java.net.InetAddress
import java.net.InetSocketAddress
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/** Android-aware TLS validation and native WebSocket ping/pong handling. */
internal class AndroidSteamConnection(http: OkHttpClient) : Connection() {
    private val client = http.newBuilder().readTimeout(0, TimeUnit.MILLISECONDS)
        .pingInterval(15, TimeUnit.SECONDS).build()
    private val ended = AtomicBoolean(false)
    @Volatile private var socket: WebSocket? = null
    private var endpoint: InetSocketAddress? = null
    override fun connect(endPoint: InetSocketAddress, timeout: Int) {
        endpoint = endPoint
        ended.set(false)
        val url = okhttp3.HttpUrl.Builder().scheme("https").host(endPoint.hostString)
            .port(endPoint.port).addPathSegment("cmsocket").addPathSegment("").build()
        socket = client.newWebSocket(Request.Builder().url(url).build(), object : WebSocketListener() {
            override fun onOpen(webSocket: WebSocket, response: Response) {
                if (ended.get()) { webSocket.cancel(); return }
                socket = webSocket
                onConnected()
            }
            override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                if (!ended.get()) onNetMsgReceived(NetMsgEventArgs(bytes.toByteArray(), endPoint))
            }
            override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                webSocket.close(code, null)
                finish(false)
            }
            override fun onClosed(webSocket: WebSocket, code: Int, reason: String) { finish(false) }
            override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                android.util.Log.w("VexaSteamTransport", "WebSocket transport failed: ${t.javaClass.simpleName}")
                finish(false)
            }
        })
    }
    private fun finish(user: Boolean) {
        if (ended.compareAndSet(false, true)) onDisconnected(user)
    }
    override fun disconnect(userInitiated: Boolean) {
        finish(userInitiated)
        socket?.cancel()
        socket = null
    }
    override fun send(data: ByteArray) {
        if (socket?.send(data.toByteString()) != true) finish(false)
    }
    override fun getLocalIP(): InetAddress = InetAddress.getLoopbackAddress()
    override fun getCurrentEndPoint(): InetSocketAddress? = endpoint
    override fun getProtocolTypes(): ProtocolTypes = ProtocolTypes.WEB_SOCKET
}
