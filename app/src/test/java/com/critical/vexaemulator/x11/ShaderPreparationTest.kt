package com.critical.vexaemulator.x11

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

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
}
