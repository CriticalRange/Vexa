package com.critical.vexaemulator.runtime

import org.junit.Assert.assertEquals
import org.junit.Test

class GameStatsTest {
    @Test
    fun processorTimeIsFoundBehindANameWithSpacesAndParentheses() {
        assertEquals(42L, GameStats.ticksOf("15695 (Brotato (x) 1.exe) S 1 2 3 4 5 6 7 8 9 10 30 12 0 0 20 0 9 0 5\n"))
    }
}
