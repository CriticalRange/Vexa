package com.critical.vexaemulator.x11

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull

class ShaderPreparationTest {
    private val complete = """
        Fossilize INFO: Playing back 4 graphics pipelines took 0.027 s (accumulated time)
        Fossilize INFO: Playing back 1 compute pipelines took 0.001 s (accumulated time)
        Fossilize INFO: Playing back 0 raytracing pipelines took 0.000 s (accumulated time)
        Fossilize INFO:   compute pipelines:           1
        Fossilize INFO:   graphics pipelines:          4
        Fossilize INFO:   raytracing pipelines:        0
    """.trimIndent()

    @Test fun `parsed counts do not falsely establish successful compilation`() {
        assertFalse(ShaderPreparation.isComplete(complete.replace("Playing back 4", "Playing back 0"), 0))
    }

    @Test fun `all recorded pipeline types must complete with clean exit`() {
        assertTrue(ShaderPreparation.isComplete(complete, 0))
        assertFalse(ShaderPreparation.isComplete(complete, 1))
        assertFalse(ShaderPreparation.isComplete("", 0))
    }

    @Test fun `skips and errors prevent complete status even with successful exit`() {
        assertFalse(ShaderPreparation.isComplete(complete + "\nFossilize WARN: unsupported, skipping.", 0))
        assertFalse(ShaderPreparation.isComplete(complete + "\nFossilize ERROR: failed to create pipeline", 0))
    }

    @Test fun `completion identity detects same size content changes and tool changes`() {
        val root = java.nio.file.Files.createTempDirectory("shader-key").toFile()
        try {
            val archive = File(root, "capture.foz").apply { writeText("AAAA") }
            val tool = File(root, "replay.so").apply { writeText("tool1") }
            val cache = File(root, "driver.bin").apply { writeBytes(ByteArray(32)) }
            val key = ShaderPreparation.completionKey(listOf(archive), listOf(tool), cache)
            val timestamp = archive.lastModified()
            assertEquals(key, ShaderPreparation.completionKey(listOf(archive), listOf(tool), cache))
            archive.writeText("BBBB"); archive.setLastModified(timestamp)
            assertNotEquals(key, ShaderPreparation.completionKey(listOf(archive), listOf(tool), cache))
            archive.writeText("AAAA"); tool.writeText("tool2")
            assertNotEquals(key, ShaderPreparation.completionKey(listOf(archive), listOf(tool), cache))
            cache.writeBytes(ByteArray(16))
            assertNull(ShaderPreparation.completionKey(listOf(archive), listOf(tool), cache))
            cache.writeBytes(ByteArray(32))
            assertNull(ShaderPreparation.completionKey(emptyList(), listOf(tool), cache))
            assertNull(ShaderPreparation.completionKey(listOf(File(root, "missing.foz")), listOf(tool), cache))
        } finally { root.deleteRecursively() }
    }
}
