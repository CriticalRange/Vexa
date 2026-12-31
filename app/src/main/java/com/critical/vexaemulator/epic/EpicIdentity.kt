package com.critical.vexaemulator.epic

import java.security.MessageDigest

/** Store identity is independent of Steam ownership and stable across installs. */
object EpicIdentity {
    fun key(appName: String): String {
        require(appName.isNotBlank() && appName.length <= 256 && appName.none { it.code < 32 }) {
            "Invalid Epic app identifier"
        }
        return "epic-" + MessageDigest.getInstance("SHA-256").digest(appName.toByteArray(Charsets.UTF_8))
            .take(16).joinToString("") { "%02x".format(it) }
    }

    fun validCacheKey(key: String): Boolean = key.matches(Regex("epic-[a-f0-9]{32}"))
}
