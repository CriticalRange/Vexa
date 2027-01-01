package com.critical.vexaemulator.steam
import com.critical.vexaemulator.steam.library.CdnServerPool
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
class CdnServerPoolTest {
    @Test fun parallelRequestsAreSpreadOverTheFirstServers() {
        val pool = CdnServerPool(listOf("a", "b", "c"), width = 2)
        assertEquals(mapOf("a" to 4, "b" to 4), List(8) { pool.take() }.groupingBy { it }.eachCount())
    }
    @Test fun fasterServerGetsMoreWork() {
        val pool = CdnServerPool(listOf("slow", "fast"))
        pool.done(pool.take(), 1000, 4_000_000)
        assertEquals("fast", pool.take()); pool.done("fast", 1000, 1_000_000)
        val share = List(10) { pool.take() }.groupingBy { it }.eachCount()
        assertTrue(share.toString(), share.getValue("fast") >= 3 * share.getValue("slow"))
    }
    @Test fun failedServerIsLeftOutUntilAllHaveFailed() {
        val pool = CdnServerPool(listOf("broken", "backup"))
        val first = List(4) { pool.take() }
        first.forEach { if (it == "broken") pool.failed(it) else pool.release(it) }
        repeat(8) { assertEquals("backup", pool.take()) }
        pool.failed("backup")
        assertTrue(List(8) { pool.take() }.contains("broken"))
    }
}
