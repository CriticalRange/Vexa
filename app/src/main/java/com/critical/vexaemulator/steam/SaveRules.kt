package com.critical.vexaemulator.steam

import `in`.dragonbra.javasteam.types.KeyValue

/** Files in [path] under [root] that match [pattern] belong in the cloud. */
data class SaveRule(
    val root: String,
    val path: String,
    val pattern: String,
    val recursive: Boolean,
    val siblings: List<String>,
)

/** On Linux the game keeps what the cloud calls [root] somewhere else. */
data class RootOverride(
    val root: String,
    val useInstead: String,
    val addPath: String,
    val transforms: List<Pair<String, String>>,
) {
    fun localPath(path: String): String =
        transforms.fold(joinPath(addPath, path)) { now, (find, replace) -> if (find.isEmpty()) now else now.replace(find, replace) }
}

/**
 * The "ufs" section of Steam's app info: where a game keeps its saves. Cloud names
 * always carry the original root and path, usually the Windows ones; the overrides
 * say where that is on Linux.
 */
class SaveRules(val rules: List<SaveRule>, val overrides: List<RootOverride>, val maxFiles: Int, val maxBytes: Long) {
    companion object {
        val NONE = SaveRules(emptyList(), emptyList(), 0, 0)

        fun parse(ufs: KeyValue): SaveRules = SaveRules(
            rules = ufs["savefiles"].children.mapNotNull { entry ->
                val systems = entry["platforms"].children.map { it.text().lowercase() }
                if (systems.isNotEmpty() && "linux" !in systems && "all" !in systems) return@mapNotNull null
                SaveRule(
                    root = entry["root"].text().ifEmpty { return@mapNotNull null },
                    path = cleanPath(entry["path"].text()),
                    pattern = cleanPath(entry["pattern"].text()).ifEmpty { "*" },
                    recursive = entry["recursive"].text().let { it.isNotEmpty() && it != "0" },
                    siblings = entry["siblings"].text().split(',', ';', '|', ' ').map { it.trim().trimStart('.') }.filter { it.isNotEmpty() },
                )
            },
            overrides = ufs["rootoverrides"].children.mapNotNull { entry ->
                val systems = (entry["os"].text() + "," + entry["oslist"].text()).lowercase().split(',').map { it.trim() }
                val linux = ("linux" in systems) != (entry["oscompare"].text() == "!=")
                if (!linux) return@mapNotNull null
                RootOverride(
                    root = entry["root"].text(), useInstead = entry["useinstead"].text(),
                    addPath = cleanPath(entry["addpath"].text()),
                    transforms = entry["pathtransforms"].children.map { cleanPath(it["find"].text()) to cleanPath(it["replace"].text()) },
                )
            },
            maxFiles = ufs["maxnumfiles"].text().toIntOrNull() ?: 0,
            maxBytes = ufs["quota"].text().toLongOrNull() ?: 0,
        )

        private fun KeyValue.text(): String = value.orEmpty().trim()
    }
}

/** Forward slashes, no empty or "." parts: "/Saves\\.//a/" is "Saves/a". */
internal fun cleanPath(path: String): String =
    path.replace('\\', '/').split('/').filter { it.isNotEmpty() && it != "." }.joinToString("/")

internal fun joinPath(first: String, second: String): String =
    listOf(first, second).filter { it.isNotEmpty() }.joinToString("/")
