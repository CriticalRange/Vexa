package com.critical.vexaemulator.guest

import java.io.File
import java.nio.file.Files
import java.nio.file.StandardCopyOption

/**
 * VEXA's DXVK for the x86 Proton.
 *
 * The DXVK that comes with Proton rejects the phone's GPU because dualSrcBlend is missing. Proton
 * copies its DXVK into a game's prefix at every start, so ours has to be where Proton takes it from.
 * Proton's own files are kept beside it in dxvk-original.
 */
object WindowsGraphics {
    private val directories = mapOf("x86_64" to "x86_64-windows", "i386" to "i386-windows")

    /** [assets] lists a directory of compat/dxvk; [read] returns one of its files. */
    fun install(proton: File, assets: (String) -> List<String>, read: (String) -> ByteArray): Int {
        val root = File(proton, "files/lib/wine/dxvk")
        val originals = File(proton, "files/lib/wine/dxvk-original")
        var changed = 0
        for ((arch, directory) in directories) {
            val target = File(root, directory)
            if (!target.isDirectory) continue
            for (name in assets(arch).filter { it.endsWith(".dll") }) {
                val installed = File(target, name)
                val bytes = read("$arch/$name")
                if (installed.length() == bytes.size.toLong() && installed.readBytes().contentEquals(bytes)) continue
                val original = File(originals, "$directory/$name")
                if (installed.isFile && !original.exists()) {
                    original.parentFile?.mkdirs()
                    val partial = File(original.path + ".part")
                    installed.copyTo(partial, overwrite = true)
                    replace(partial, original)
                }
                val fresh = File(target, ".$name.vexa-new")
                fresh.writeBytes(bytes)
                fresh.setReadable(true, false)
                replace(fresh, installed)
                ++changed
            }
        }
        return changed
    }

    /** Earlier versions put DXVK beside one game's executable. Put back what was there. */
    fun restoreGameFolder(game: File, backup: File) {
        val marker = File(game, ".vexa-dxvk.json")
        if (!marker.isFile) return
        for (name in listOf("d3d11.dll", "dxgi.dll")) {
            val original = File(backup, name)
            val installed = File(game, name)
            if (original.isFile) {
                val fresh = File(game, ".$name.vexa-new")
                original.copyTo(fresh, overwrite = true)
                replace(fresh, installed)
            } else {
                installed.delete()
            }
        }
        marker.delete()
    }

    private fun replace(from: File, to: File) {
        Files.move(from.toPath(), to.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE)
    }
}
