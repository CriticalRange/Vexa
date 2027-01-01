package com.critical.vexaemulator.steam

import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException

class CloudSavesTest {
    @get:Rule val temp = TemporaryFolder()

    private class FakeCloud : CloudApi {
        val files = mutableMapOf<String, Pair<ByteArray, Long>>()
        val deleted = mutableSetOf<String>()
        var downloadsFail = false
        var loseUploads = false
        var offline = false
        var downloads = 0
        fun put(name: String, text: String, time: Long = 1_000) { files[name] = text.toByteArray() to time }
        fun text(name: String) = files[name]?.first?.decodeToString()
        override suspend fun list(): List<RemoteSave> {
            if (offline) throw IOException("offline")
            return files.map { (name, file) ->
                RemoteSave(name, sha1(file.first), file.second, file.first.size.toLong(), name in deleted)
            }
        }
        override suspend fun download(save: RemoteSave): ByteArray {
            downloads++
            if (downloadsFail) throw IOException("lost")
            return files.getValue(save.name).first
        }
        override suspend fun upload(files: List<CloudUpload>) {
            if (!loseUploads) files.forEach { this.files[it.name] = it.bytes to it.time; deleted -= it.name }
        }
    }

    private val cloud = FakeCloud()
    private val base = mutableMapOf<String, String>()
    private lateinit var home: File
    private lateinit var game: File
    private lateinit var store: File
    private var clock = 10_000L

    @Before fun folders() {
        home = temp.newFolder("home"); game = temp.newFolder("game"); store = temp.newFolder("store")
    }

    private fun history() = SaveHistory(File(store, "history"), File(store, "backup")) { clock++ }
    private fun saves(appId: Int = DEAD_CELLS) =
        CloudSaves(cloud, SaveLocations(home, game, appId), history(), base, { clock++ })

    private fun installed(name: String) = File(game, "save/$name")
    private fun write(file: File, text: String) { file.parentFile!!.mkdirs(); file.writeText(text) }
    private fun pull(appId: Int = DEAD_CELLS, choose: (List<CloudConflict>) -> Map<String, CloudChoice> = { error("asked about $it") }) =
        runBlocking { saves(appId).pull({}, choose) }
    private fun push(appId: Int = DEAD_CELLS, replace: Set<String> = emptySet()) = runBlocking { saves(appId).push(replace) }
    private fun keptTexts(name: String) = history().versions(name).map { it.file.readText() }

    @Test fun firstLaunchPutsCloudSavesWhereDeadCellsReadsThem() {
        cloud.put("user_0.dat", "years of progress")
        assertEquals(1, pull().downloaded)
        assertEquals("years of progress", installed("user_0.dat").readText())
    }

    @Test fun progressIsUploadedWithoutAskingAndTheOldCloudCopyIsKept() {
        cloud.put("user_0.dat", "old")
        pull()
        write(installed("user_0.dat"), "played")
        assertEquals(1, push().uploaded)
        assertEquals("played", cloud.text("user_0.dat"))
        assertEquals(listOf("old"), keptTexts("user_0.dat"))
        // Nothing left to do or to ask.
        assertEquals(1, pull().upToDate)
        assertEquals(0, push().uploaded)
    }

    // What happened on the phone: the older build noted the cloud file as synced but
    // the game never saw it and began a new save. That must not replace the real one.
    @Test fun aFreshSaveNeverReplacesACloudSaveTheGameDidNotSee() {
        cloud.put("user_0.dat", "years of progress")
        base["user_0.dat"] = sha1("years of progress".toByteArray())
        write(installed("user_0.dat"), "new game")
        val result = push()
        assertEquals(0, result.uploaded)
        assertEquals(1, result.conflicts)
        assertEquals("years of progress", cloud.text("user_0.dat"))
    }

    @Test fun eachConflictFollowsItsOwnChoiceAndTheLoserIsKept() {
        cloud.put("user_0.dat", "cloud 0"); cloud.put("user_1.dat", "cloud 1")
        write(installed("user_0.dat"), "device 0"); write(installed("user_1.dat"), "device 1")
        pull { asked ->
            assertEquals(setOf("user_0.dat", "user_1.dat"), asked.map { it.name }.toSet())
            mapOf("user_0.dat" to CloudChoice.Remote, "user_1.dat" to CloudChoice.Local)
        }
        assertEquals("cloud 0", installed("user_0.dat").readText())
        assertEquals(listOf("device 0"), keptTexts("user_0.dat"))
        assertEquals("device 1", installed("user_1.dat").readText())
        push()
        assertEquals("device 1", cloud.text("user_1.dat"))
        assertEquals(listOf("cloud 1"), keptTexts("user_1.dat"))
    }

    @Test fun cloudChangedElsewhereIsFetchedButAskedWhenBothChanged() {
        cloud.put("user_0.dat", "a"); pull()
        cloud.put("user_0.dat", "b")
        assertEquals(1, pull().downloaded)
        assertEquals("b", installed("user_0.dat").readText())
        write(installed("user_0.dat"), "here"); cloud.put("user_0.dat", "there")
        assertEquals(1, push().conflicts)
        assertEquals("there", cloud.text("user_0.dat"))
        var asked = 0
        pull { asked = it.size; mapOf("user_0.dat" to CloudChoice.Local) }
        assertEquals(1, asked)
    }

    @Test fun manyFilesArriveAndOnesAlreadyHereAreNotDownloadedAgain() {
        repeat(20) { cloud.put("user_$it.dat", "save $it") }
        write(File(home, ".local/share/vexa/steam/$DEAD_CELLS/remote/user_3.dat"), "save 3")
        assertEquals(20, pull().downloaded)
        assertEquals(19, cloud.downloads)
        repeat(20) { assertEquals("save $it", installed("user_$it.dat").readText()) }
    }

    @Test fun noUploadWhenTheCloudCopyCannotBeKeptFirst() {
        cloud.put("user_0.dat", "old"); pull()
        write(installed("user_0.dat"), "played")
        cloud.downloadsFail = true
        assertEquals(1, push().failed)
        assertEquals("old", cloud.text("user_0.dat"))
    }

    @Test fun aLostUploadIsReportedAndTriedAgain() {
        cloud.put("user_0.dat", "old"); pull()
        write(installed("user_0.dat"), "played")
        cloud.loseUploads = true
        val lost = push()
        assertEquals(0, lost.uploaded); assertEquals(1, lost.failed)
        cloud.loseUploads = false
        assertEquals(1, push().uploaded)
    }

    @Test fun emptyForeignAndDeletedFilesStayOut() {
        cloud.put("user_0.dat", "old"); cloud.put("user_2.dat", "gone"); pull()
        cloud.deleted += "user_2.dat"
        write(installed("user_0.dat"), "")
        write(installed("user_2.dat"), "still here")
        write(installed("steam_cloud.dat"), "0"); write(installed("backup-1.zip"), "zip")
        write(installed("user_3.dat"), "new slot")
        assertEquals(1, push().uploaded)
        assertEquals("old", cloud.text("user_0.dat"))
        assertEquals("gone", cloud.text("user_2.dat"))
        assertEquals("new slot", cloud.text("user_3.dat"))
        assertFalse("steam_cloud.dat" in cloud.files || "backup-1.zip" in cloud.files)
    }

    @Test fun anEarlierCopyCanBeRestoredAndIsThenUploaded() = runBlocking {
        cloud.put("user_0.dat", "good"); pull()
        write(installed("user_0.dat"), "bad"); push()
        val good = saves().entries().single().versions.single { it.file.readText() == "good" }
        saves().restore("user_0.dat", good)
        assertEquals("good", installed("user_0.dat").readText())
        assertTrue("bad" in keptTexts("user_0.dat"))
        assertEquals(CloudState.DeviceNewer, saves().entries().single().state)
        assertEquals(1, push().uploaded)
        assertEquals("good", cloud.text("user_0.dat"))
    }

    @Test fun savesKeptByOlderBuildsAndOfflineSavesAreListed() = runBlocking {
        write(File(store, "backup/user_0.dat"), "from the old build")
        write(installed("user_0.dat"), "now")
        cloud.offline = true
        val entry = saves().entries().single()
        assertEquals(null, entry.state)
        assertEquals("from the old build", entry.versions.single().file.readText())
        assertTrue(File(store, "backup/user_0.dat").isFile)
    }

    @Test fun otherGamesKeepUsingRemoteStorageAndStayInsideTheirFolders() {
        cloud.put("slot.sav", "x"); cloud.put("../../../../../escape", "x"); cloud.put("%WinMyDocuments%/a", "x")
        cloud.put("%GameInstall%/data/a.sav", "a")
        val result = pull(10)
        assertEquals(2, result.downloaded); assertEquals(2, result.unmapped)
        assertEquals("x", File(home, ".local/share/vexa/steam/10/remote/slot.sav").readText())
        assertEquals("a", File(game, "data/a.sav").readText())
        assertFalse(File(game, "save").exists())
    }

    @Test fun truckProfilesGoToTheirXdgFolder() {
        cloud.put("profiles/1/game.sii", "truck")
        pull(227300)
        assertEquals("truck", File(home, ".local/share/Euro Truck Simulator 2/profiles/1/game.sii").readText())
    }

    @Test fun onlyTenEarlierCopiesAreKept() {
        val kept = history()
        repeat(14) { kept.add("a/b.sav", "v$it".toByteArray(), 1, fromCloud = false) }
        assertEquals((13 downTo 4).map { "v$it" }, kept.versions("a/b.sav").map { it.file.readText() })
        assertEquals(listOf("a/b.sav"), kept.names())
    }

    @Test fun aSaveTheCloudSpellsDifferentlyIsNotUploadedTwice() {
        val rules = SaveRules(listOf(SaveRule("gameinstall", "Saves", "*.sav", false, emptyList())), emptyList(), 2, 0)
        fun withRules() = CloudSaves(cloud, SaveLocations(home, game, 10, rules), history(), base, { clock++ }, rules)
        cloud.put("%GameInstall%/Saves/1.sav", "one")
        runBlocking { withRules().pull({}) { error("asked") } }
        write(File(game, "Saves/1.sav"), "one, played"); write(File(game, "Saves/2.sav"), "two"); write(File(game, "Saves/3.sav"), "three")
        val result = runBlocking { withRules().push() }
        // The game may keep two files in the cloud, so the third one stays here.
        assertEquals(2, result.uploaded); assertEquals(1, result.failed)
        assertEquals(2, cloud.files.size)
        assertEquals("one, played", cloud.text("%GameInstall%/Saves/1.sav"))
    }

    private companion object { const val DEAD_CELLS = 588650 }
}
