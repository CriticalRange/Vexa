package com.critical.vexaemulator.steam

import android.content.Context
import android.net.LocalSocket
import android.net.LocalSocketAddress
import org.json.JSONArray
import org.json.JSONObject
import java.io.DataInputStream
import java.io.File
import java.io.IOException
import java.security.SecureRandom

// Signs Valve's own client in with the session VEXA already has, by calling the function the
// client's login window calls. The token only travels through a socket in VEXA's private folder
// and must never reach a log, an exception message or a command line.
object SteamClientLogin {
    // The client's EResult: 1 means signed in. Null when VEXA itself has no saved session.
    fun signIn(context: Context): Int? {
        val session = SteamSessionStore.load(context) ?: return null
        if (session.refreshToken.isBlank() || session.accountName.isBlank()) return null
        val door = File(context.filesDir, "sipc/door")
        val page = interfacePage(get(door, "/json")) ?: throw IOException("Steam's interface is not ready")
        val script = signInScript(session.refreshToken, session.accountName)
        val request = JSONObject().put("id", 1).put("method", "Runtime.evaluate").put(
            "params",
            JSONObject().put("expression", script).put("awaitPromise", true).put("returnByValue", true),
        )
        return signInResult(ask(door, page, request.toString()))
    }

    internal fun signInScript(token: String, account: String): String =
        "SteamClient.Auth.SetLoginToken(${JSONObject.quote(token)},${JSONObject.quote(account)}).then(r=>r.result)"

    internal fun interfacePage(list: String): String? {
        val pages = JSONArray(list)
        for (i in 0 until pages.length()) {
            val page = pages.getJSONObject(i)
            if (page.optString("title") == "SharedJSContext") {
                return page.getString("webSocketDebuggerUrl").substringAfter("://").substringAfter('/').let { "/$it" }
            }
        }
        return null
    }

    // An error answer can quote the script, so only its absence of a result is reported.
    internal fun signInResult(answer: String): Int {
        val value = JSONObject(answer).optJSONObject("result")?.optJSONObject("result")?.opt("value")
        return (value as? Number)?.toInt() ?: throw IOException("Steam's client did not accept the call")
    }

    private fun open(door: File) = LocalSocket().apply {
        connect(LocalSocketAddress(door.path, LocalSocketAddress.Namespace.FILESYSTEM))
        soTimeout = 30_000
    }

    private fun head(input: DataInputStream): String {
        val text = StringBuilder()
        while (!text.endsWith("\r\n\r\n")) {
            if (text.length > 16_384) throw IOException("Answer header is too long")
            text.append(input.readByte().toInt().toChar())
        }
        return text.toString()
    }

    private fun get(door: File, path: String): String = open(door).use { socket ->
        socket.outputStream.write("GET $path HTTP/1.1\r\nHost: 127.0.0.1:8080\r\n\r\n".toByteArray())
        val input = DataInputStream(socket.inputStream.buffered())
        val size = Regex("content-length: *(\\d+)", RegexOption.IGNORE_CASE).find(head(input))
            ?.groupValues?.get(1)?.toInt() ?: throw IOException("Answer has no length")
        if (size > 4_000_000) throw IOException("Answer is too long")
        ByteArray(size).also(input::readFully).toString(Charsets.UTF_8)
    }

    private fun ask(door: File, path: String, message: String): String = open(door).use { socket ->
        val key = android.util.Base64.encodeToString(ByteArray(16).also(SecureRandom()::nextBytes), android.util.Base64.NO_WRAP)
        val output = socket.outputStream
        output.write(
            ("GET $path HTTP/1.1\r\nHost: 127.0.0.1:8080\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n" +
                "Sec-WebSocket-Key: $key\r\nSec-WebSocket-Version: 13\r\n\r\n").toByteArray(),
        )
        val input = DataInputStream(socket.inputStream.buffered())
        if (!head(input).startsWith("HTTP/1.1 101")) throw IOException("Steam's interface refused the connection")
        output.write(frame(message.toByteArray(), ByteArray(4).also(SecureRandom()::nextBytes)))
        generateSequence { readMessage(input) }.first { JSONObject(it).optInt("id") == 1 }
    }

    internal fun frame(body: ByteArray, mask: ByteArray): ByteArray {
        require(body.size <= 0xffff)
        val head = if (body.size < 126) byteArrayOf(0x81.toByte(), (0x80 or body.size).toByte())
        else byteArrayOf(0x81.toByte(), 0xfe.toByte(), (body.size shr 8).toByte(), body.size.toByte())
        return head + mask + ByteArray(body.size) { (body[it].toInt() xor mask[it and 3].toInt()).toByte() }
    }

    internal fun readMessage(input: DataInputStream): String {
        var text = ByteArray(0)
        while (true) {
            val first = input.readUnsignedByte()
            val short = input.readUnsignedByte() and 0x7f
            val size = when (short) { 126 -> input.readUnsignedShort().toLong(); 127 -> input.readLong(); else -> short.toLong() }
            if (size < 0 || size + text.size > 4_000_000) throw IOException("Answer is too long")
            val part = ByteArray(size.toInt()).also(input::readFully)
            when (first and 0x0f) {
                0, 1, 2 -> { text += part; if (first and 0x80 != 0) return text.toString(Charsets.UTF_8) }
                8 -> throw IOException("Steam's interface closed the connection")
            }
        }
    }
}
