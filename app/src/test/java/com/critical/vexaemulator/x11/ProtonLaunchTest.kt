package com.critical.vexaemulator.x11

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.Inet4Address
import java.net.InetAddress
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

    @Test fun `preload replaces historical ABI-specific paths and preserves other libraries`() {
        assertEquals(
            "libvexa_glxonce.so:libgame.so:libaudio.so",
            ProtonLaunch.glxOncePreload(
                listOf("LD_PRELOAD=/usr/lib/x86_64-linux-gnu/libvexa_glxonce.so libgame.so:libvexa_glxonce.so:libaudio.so"),
            ),
        )
    }

    @Test fun `session env keeps the known proton controls`() {
        val env =
            ProtonLaunch.sessionEnv(
                rootfs = "/data/proton-rootfs",
                appId = "90000011",
                home = "/data/compatdata/90000011/home",
                prefix = "/data/compatdata/90000011/pfx",
                temporary = "/data/wtmp",
                socket = "/data/proton-rootfs/tmp/.X11-unix/X0",
                overrides =
                    listOf(
                        "HOME=/data/guests/game",
                        "DISPLAY=:1",
                        "PROTON_NO_ESYNC=0",
                        "SteamUser=ada",
                        "LD_LIBRARY_PATH=.",
                        "LD_PRELOAD=libgame.so",
                    ),
            )
        assertEquals("/data/compatdata/90000011/home", value(env, "HOME"))
        assertEquals(":0", value(env, "DISPLAY"))
        assertEquals("0", value(env, "PROTON_NO_ESYNC"))
        assertEquals("1", value(env, "PROTON_NO_FSYNC"))
        assertEquals("0", value(env, "PROTON_USE_XALIA"))
        assertEquals("0", value(env, "PROTON_USE_ARM64"))
        assertFalse(env.any { it.startsWith("MESA_LOADER_DRIVER_OVERRIDE=") || it.startsWith("GALLIUM_DRIVER=") || it.startsWith("LIBGL_DRI3_DISABLE=") })
        assertEquals("1", value(env, "VEXA_REAL_X11"))
        assertEquals("external-x11", value(env, "VEXA_PROTON_DISPLAY_BACKEND"))
        assertEquals("1", value(env, "VEXA_X11_VULKAN"))
        assertEquals("/data/proton-rootfs", value(env, "VEXA_PROTON_ROOTFS"))
        assertEquals("90000011", value(env, "SteamAppId"))
        assertEquals("ada", value(env, "SteamUser"))
        assertEquals(".", value(env, "LD_LIBRARY_PATH"))
        assertEquals("libvexa_glxonce.so:libgame.so", value(env, "LD_PRELOAD"))
        assertFalse(env.any { it.startsWith("WINEDEBUG=") || it.startsWith("DXVK_LOG_LEVEL=") || it.startsWith("LD_DEBUG=") })
        assertFalse(env.any { it.startsWith("PROTON_USE_WINED3D=") || it.startsWith("VEXA_PROTON_PATH=") })
        assertTrue(env.none { it.substringBefore('=').isEmpty() })
    }

    @Test fun `sync defaults remain conservative and fsync cannot override Android fallback`() {
        val env = ProtonLaunch.sessionEnv("/root", "1", "/home", "/prefix", "/tmp", "/socket",
            listOf("PROTON_NO_FSYNC=0"))
        assertEquals("1", value(env, "PROTON_NO_ESYNC"))
        assertEquals("1", value(env, "PROTON_NO_FSYNC"))
    }

    @Test(expected = IllegalArgumentException::class)
    fun `invalid esync override is rejected`() {
        ProtonLaunch.sessionEnv("/root", "1", "/home", "/prefix", "/tmp", "/socket",
            listOf("PROTON_NO_ESYNC=maybe"))
    }

    @Test fun `direct NT syscall workaround is scoped and can be disabled`() {
        fun environment(id: String, overrides: List<String> = emptyList()) =
            ProtonLaunch.sessionEnv("/root", id, "/home", "/prefix", "/tmp", "/socket", overrides)
        val brawlhalla = environment("291550")
        assertEquals("0", value(brawlhalla, "PROTON_NO_ESYNC"))
        assertEquals("1", value(environment("291550", listOf("PROTON_NO_ESYNC=1")), "PROTON_NO_ESYNC"))
        assertEquals("libvexa_netif.so:libvexa_glxonce.so", value(brawlhalla, "LD_PRELOAD"))
        assertEquals("libvexa_netif.so:libvexa_glxonce.so:libcustom.so", value(environment("291550",
            listOf("LD_PRELOAD=/old/libvexa_netif.so:libcustom.so")), "LD_PRELOAD"))
        assertFalse(value(environment("1794680"), "LD_PRELOAD")!!.contains("netif"))
        assertEquals("1", value(brawlhalla, "VEXA_WINE_DIRECT_SYSCALLS"))
        assertEquals("1", value(brawlhalla, "FEX_NEEDSSECCOMP"))
        assertEquals("full", value(brawlhalla, "FEX_SMCCHECKS"))
        assertFalse(environment("1794680").any { it.startsWith("FEX_SMCCHECKS=") })
        assertEquals("mman", value(environment("291550", listOf("FEX_SMCCHECKS=mman")), "FEX_SMCCHECKS"))
        assertEquals("winepulse.drv=d", value(brawlhalla, "WINEDLLOVERRIDES"))
        assertFalse(environment("1794680").any { it.startsWith("VEXA_WINE_DIRECT_SYSCALLS=") })
        val explicit = environment("291550", listOf("VEXA_WINE_DIRECT_SYSCALLS=0", "WINEDLLOVERRIDES=version=n"))
        assertEquals("0", value(explicit, "VEXA_WINE_DIRECT_SYSCALLS"))
        assertEquals(1, explicit.count { it.startsWith("VEXA_WINE_DIRECT_SYSCALLS=") })
        assertEquals("version=n", value(explicit, "WINEDLLOVERRIDES"))
    }

    @Test fun `Tomb Raider keeps native graphics with scoped network and esync defaults`() {
        val env = ProtonLaunch.sessionEnv("/root", "203160", "/home", "/prefix", "/tmp", "/socket", emptyList())
        assertEquals("0", value(env, "PROTON_NO_ESYNC"))
        assertEquals("libvexa_netif.so:libvexa_glxonce.so", value(env, "LD_PRELOAD"))
        assertEquals("-all", value(env, "WINEDEBUG"))
        assertFalse(env.any { it.startsWith("PROTON_USE_WINED3D=") || it.startsWith("FEX_SMCCHECKS=") })
    }

    @Test fun `guest network snapshot formats proc net route rows in little-endian hex`() {
        fun ipv4(a: Int, b: Int, c: Int, d: Int) =
            InetAddress.getByAddress(byteArrayOf(a.toByte(), b.toByte(), c.toByte(), d.toByte())) as Inet4Address
        val defaultRoute = GuestNetworkSnapshot.formatRouteRow(
            iface = "wlan0",
            destination = ipv4(0, 0, 0, 0),
            prefixLength = 0,
            gateway = ipv4(192, 168, 1, 1),
        )
        assertEquals("wlan0\t00000000\t0101A8C0\t0003\t0\t0\t0\t00000000\t0\t0\t0", defaultRoute)
        val localSubnet = GuestNetworkSnapshot.formatRouteRow(
            iface = "wlan0",
            destination = ipv4(192, 168, 1, 0),
            prefixLength = 24,
            gateway = ipv4(0, 0, 0, 0),
        )
        assertEquals("wlan0\t0001A8C0\t00000000\t0001\t0\t0\t0\t00FFFFFF\t0\t0\t0", localSubnet)
        assertNull(GuestNetworkSnapshot.formatRouteRow("bad iface", ipv4(0, 0, 0, 0), 0, null))
        assertNull(GuestNetworkSnapshot.formatRouteRow("wlan0", ipv4(0, 0, 0, 0), 0, null, type = 2))
        val table = GuestNetworkSnapshot.formatRouteTable(listOf(defaultRoute!!, localSubnet!!, defaultRoute))
        assertEquals(3, table.lines().filter { it.isNotEmpty() }.size)
    }

    private fun value(
        env: List<String>,
        key: String,
    ): String? = env.lastOrNull { it.startsWith("$key=") }?.substringAfter('=')
}
