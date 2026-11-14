package com.critical.vexaemulator.steam
import com.critical.vexaemulator.steam.library.CdnServerPool
import org.junit.Assert.assertEquals
import org.junit.Test
class CdnServerPoolTest {
    @Test fun healthyEndpointRemainsSelected() {
        val pool = CdnServerPool(listOf("local", "backup"))
        repeat(32) { assertEquals("local", pool.current()) }
    }
    @Test fun concurrentStaleFailuresDoNotSkipHealthyBackup() {
        val pool = CdnServerPool(listOf("broken", "backup", "third"))
        repeat(16) { pool.failed("broken") }
        assertEquals("backup", pool.current())
        pool.failed("backup")
        assertEquals("third", pool.current())
    }
}
