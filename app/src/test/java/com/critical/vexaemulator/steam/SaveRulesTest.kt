package com.critical.vexaemulator.steam

import `in`.dragonbra.javasteam.types.KeyValue
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

/** The .vdf files are the real "ufs" sections Steam publishes for these games. */
class SaveRulesTest {
    @get:Rule val temp = TemporaryFolder()
    private lateinit var home: File
    private lateinit var game: File

    @Before fun folders() { home = temp.newFolder("home").canonicalFile; game = temp.newFolder("game").canonicalFile }

    private fun rules(appId: Int) = SaveRules.parse(checkNotNull(KeyValue.loadFromString(
        checkNotNull(javaClass.getResource("/ufs/$appId.vdf")).readText())))

    private fun places(appId: Int, steamId: Long = STEAM_ID) = SaveLocations(home, game, appId, rules(appId), steamId)

    /** The cloud name leads to [file], and that file leads back to the same cloud name. */
    private fun bothWays(appId: Int, name: String, file: File) {
        assertEquals(file, places(appId).resolve(name))
        file.parentFile!!.mkdirs(); file.writeText("save")
        assertEquals(listOf(name), places(appId).localNames())
    }

    @Test fun stardewValleyUsesItsLinuxFolder() = bothWays(
        413150, "%WinAppDataRoaming%StardewValley/Saves/Farm_1/Farm_1", File(home, ".config/StardewValley/Saves/Farm_1/Farm_1"))

    @Test fun celesteMovesFromTheInstallFolderToXdgData() = bothWays(
        504230, "%GameInstall%Saves/0.celeste", File(home, ".local/share/Celeste/Saves/0.celeste"))

    @Test fun hollowKnight() = bothWays(
        367520, "%WinAppDataLocalLow%Team Cherry/Hollow Knight/user1.dat",
        File(home, ".config/unity3d/Team Cherry/Hollow Knight/user1.dat"))

    @Test fun rimWorld() = bothWays(
        294100, "%WinAppDataLocalLow%Ludeon Studios/RimWorld by Ludeon Studios/Saves/Colony.rws",
        File(home, ".config/unity3d/Ludeon Studios/RimWorld by Ludeon Studios/Saves/Colony.rws"))

    @Test fun dontStarveTogetherUsesTheAccountFolder() = bothWays(
        322330, "%WinMyDocuments%DoNotStarveTogether/$ACCOUNT/CloudSaves/a/b",
        File(home, ".klei/DoNotStarveTogether/$ACCOUNT/CloudSaves/a/b"))

    @Test fun slayTheSpireStaysInItsInstallFolder() = bothWays(
        646570, "%GameInstall%preferences/STSPlayer", File(game, "preferences/STSPlayer"))

    @Test fun portal2TakesTheScreenshotNextToASaveOnly() {
        val folder = File(game, "portal2/SAVE/$STEAM_ID").apply { mkdirs() }
        listOf("quick.sav", "quick.tga", "other.tga", "notes.txt").forEach { File(folder, it).writeText("x") }
        File(game, "portal2/SAVE/1/").mkdirs(); File(game, "portal2/SAVE/1/theirs.sav").writeText("x")
        assertEquals(listOf("quick.sav", "quick.tga").map { "%GameInstall%portal2/SAVE/$STEAM_ID/$it" }, places(620).localNames().sorted())
    }

    @Test fun withoutAnAccountItsFolderIsNotGuessed() {
        File(game, "portal2/SAVE/{64BitSteamID}").mkdirs(); File(game, "portal2/SAVE/{64BitSteamID}/a.sav").writeText("x")
        assertEquals(emptyList<String>(), places(620, steamId = 0).localNames())
    }

    @Test fun spellingOfSlashesAndCaseDoesNotMatter() {
        val save = File(home, ".local/share/Celeste/Saves/0.celeste")
        for (name in listOf("%GameInstall%/Saves/0.celeste", "%gameinstall%saves/0.celeste", "%GameInstall%Saves\\0.celeste"))
            assertEquals(save, places(504230).resolve(name))
    }

    @Test fun foldersOfOtherSystemsAndEscapesAreRefused() {
        assertNull(places(504230).resolve("%WinMyDocuments%a.sav"))
        assertNull(places(646570).resolve("%GameInstall%preferences/../../../secret"))
    }

    @Test fun rulesSurviveBeingKeptOnDisk() {
        val file = File(temp.root, "ufs.vdf")
        for (text in listOf(javaClass.getResource("/ufs/413150.vdf")!!.readText(), null)) {
            val fresh = text?.let { KeyValue.loadFromString(it) } ?: KeyValue("ufs")
            fresh.saveToFile(file, false)
            val kept = SaveRules.parse(checkNotNull(KeyValue.loadFromString(file.readText())))
            assertEquals(SaveRules.parse(fresh).rules, kept.rules)
            assertEquals(SaveRules.parse(fresh).overrides, kept.overrides)
        }
    }

    private companion object {
        const val STEAM_ID = 76561197960265728L + 4242
        const val ACCOUNT = 4242L
    }
}
