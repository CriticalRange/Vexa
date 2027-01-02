package com.critical.vexaemulator

import com.critical.vexaemulator.guest.GuestCatalog
import java.io.File
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class GuestCatalogTest {
    @get:Rule val folder = TemporaryFolder()

    @Test fun builtInGameIsListedOnlyWhenItsFilesExist() {
        fun ids() = GuestCatalog.listed(folder.root).map { it.id }
        assertFalse("brotato" in ids())
        File(folder.root, "guests/brotato").mkdirs()
        File(folder.root, "guests/brotato/Brotato.x86_64").writeText("x")
        assertTrue("brotato" in ids())
    }

    @Test fun testProgramsAreHiddenButCanBeStarted() {
        assertTrue(GuestCatalog.listed(folder.root).none { it.id == "hello" || it.id == "es2gears" })
        assertTrue(GuestCatalog.find("es2gears") != null)
    }
}
