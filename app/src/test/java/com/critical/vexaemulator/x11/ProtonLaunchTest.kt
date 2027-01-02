package com.critical.vexaemulator.x11

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.file.Files

class ProtonLaunchTest {
    @Test fun `texture caches isolate arbitrary game identities and pin ASTC without profiling`() {
        val files = Files.createTempDirectory("vexa-texture-environment").toFile()
        try {
            val old = java.io.File(files, "texturecache/steam-90000011/v2/block").apply { parentFile!!.mkdirs(); writeText("old") }
            val first = ProtonLaunch.textureEnvironment(files, "/native", "steam-90000011")
            val other = ProtonLaunch.textureEnvironment(files, "/native", "epic-example")
            assertTrue(java.io.File(value(first, "VEXA_BCN_CACHE_DIR")!!).isDirectory)
            assertFalse(value(first, "VEXA_BCN_CACHE_DIR") == value(other, "VEXA_BCN_CACHE_DIR"))
            assertEquals("1", value(first, "BCN_TRANSCODE_TO_ASTC"))
            assertEquals("0", value(first, "BCN_TRANSCODE_TO_ETC2"))
            assertEquals("0", value(first, "BCN_SAMPLE_GPU_COUNTERS"))
            assertEquals("/native", value(first, "VEXA_VULKAN_LAYER_PATH"))
            assertTrue(value(first, "VEXA_BCN_CACHE_DIR")!!.endsWith("v3"))
            assertFalse(old.parentFile!!.exists())
            assertEquals("2048", value(first, "VEXA_BCN_DISK_MB"))
            assertEquals("64", value(first, "VEXA_BCN_GPU_MB"))
            assertEquals("32", value(first, "VEXA_BCN_WORK_MB"))
        } finally { files.deleteRecursively() }
    }

    @Test(expected = IllegalArgumentException::class)
    fun `texture cache rejects path traversal`() {
        ProtonLaunch.textureEnvironment(java.io.File("unused"), "/native", "../other")
    }

    @Test fun `detailed HUD is opt in and explicit overrides take precedence`() {
        assertEquals(emptyList<String>(), ProtonLaunch.performanceHudEnvironment(false, emptyList()))
        assertEquals(listOf("DXVK_HUD=fps,cpuload,gpuload,compiler,left=20"), ProtonLaunch.performanceHudEnvironment(true, emptyList()))
        assertEquals(emptyList<String>(), ProtonLaunch.performanceHudEnvironment(true, listOf("DXVK_HUD=0")))
        assertEquals(emptyList<String>(), ProtonLaunch.performanceHudEnvironment(true, listOf("DXVK_HUD=fps")))
    }

    private fun value(
        env: List<String>,
        key: String,
    ): String? = env.lastOrNull { it.startsWith("$key=") }?.substringAfter('=')
}
