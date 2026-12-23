package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BandDataCheckTest {
    private class FakeCaches : BandDataCheck.Caches {
        var apps: List<BandInstall.Slot?>? = null; var order: List<String>? = null; var orderDirty = false
        var tiles: List<Int>? = null; var tilesDirty = false
        var shortcuts: List<Int>? = null; var shortcutsDirty = false
        var music: MusicBandCache.Snapshot? = null
        var mapNames: List<String?>? = null
        var face: Int? = null; var newFace = 7
        var libs: Map<String, BandLibs.Record> = emptyMap()
        val saved = ArrayList<String>()
        var playlists: List<MusicPlaylists.ListEntry>? = null
        override fun apps() = apps
        override fun appOrder() = order
        override fun appOrderDirty() = orderDirty
        override fun saveApps(table: List<BandInstall.Slot?>, order: List<String>?) { saved += "apps"; apps = table; if (order != null) this.order = order }
        override fun tiles() = tiles
        override fun tilesDirty() = tilesDirty
        override fun saveTiles(selection: List<Int>) { saved += "tiles"; tiles = selection }
        override fun shortcuts() = shortcuts
        override fun shortcutsDirty() = shortcutsDirty
        override fun saveShortcuts(cells: List<Int>) { saved += "shortcuts"; shortcuts = cells }
        override fun music() = music
        override fun saveMusic(slots: List<MusicBand.Slot>) { saved += "music"; music = MusicBandCache.Snapshot(slots, 1L, false) }
        override fun playlistsRead(lists: List<MusicPlaylists.ListEntry>?) { saved += "playlists"; playlists = lists }
        override fun mapNames() = mapNames
        override fun saveMapNames(names: List<String?>) { saved += "maps"; mapNames = names }
        override fun faceId() = face
        override fun refreshFace(files: BandFiles): Int { saved += "face"; face = newFace; return newFace }
        override fun libRecords() = libs
        override fun dropLib(id: String) { saved += "lib:$id"; libs = libs - id }
    }

    private fun client(band: MockBand) = BandFiles(band.input, band.output) { }
    private fun run(check: BandDataCheck, band: MockBand, vararg sections: BandSection, progress: (Int, String) -> Unit = { _, _ -> }) =
        check.run(sections.toList(), { work -> work(client(band)) }, progress, pause = { })
    private fun noWrites(band: MockBand) = assertTrue("a read only check wrote: ${band.log}", band.log.none { it == "300" || it.startsWith("33bin") || it == "34" })

    private fun slotOf(file: ByteArray, name: String?) = BandInstall.Slot(name, file.size, BandInstall.sha256(file))
    private fun header(title: String, frames: Int = 100): ByteArray {
        val b = ByteArray(80)
        "F3SB".toByteArray().copyInto(b); b[4] = 1; b[6] = 35; b[5] = 0xBD.toByte(); b[12] = 83
        for (i in 0..3) b[8 + i] = (frames ushr (8 * i)).toByte()
        title.toByteArray().copyInto(b, 16); "Artist".toByteArray().copyInto(b, 48)
        return b + ByteArray(83 * frames)
    }
    private val alpha = f3xFile("Alpha", seed = 1)
    private val beta = f3xFile("Beta", seed = 3)

    @Test fun theMusicSongsCanComeFromTheBandsIndexWithoutReadingAnySlot() {
        val caches = FakeCaches()
        val band = MockBand()
        val song = MusicBand.Slot(3, MusicBand.State.TRACK, MusicBand.Track("Index", "Artist", MusicCodec.SBC, 100, 1000, true), 8380)
        val r = BandDataCheck(caches).run(listOf(BandSection.MUSIC), { work -> work(client(band)) }, pause = { }, music = { listOf(song) }).reports.single()
        assertEquals(BandDataCheck.Verdict.OK, r.verdict)
        assertEquals(listOf(song), caches.music!!.slots)
        assertTrue("no slot was read: ${band.log}", band.log.isEmpty())
    }

    @Test fun aMusicIndexThatDoesNotArriveFailsTheSectionAndKeepsTheCopy() {
        val caches = FakeCaches()
        val r = BandDataCheck(caches).run(listOf(BandSection.MUSIC), { work -> work(client(MockBand())) }, pause = { },
            music = { throw BandFiles.BandException("no fresh index") }).reports.single()
        assertEquals(BandDataCheck.Verdict.FAILED, r.verdict)
        assertNull(caches.music)
    }

    @Test fun aHubTableThatDiffersIsReplacedByTheBandsAndReported() {
        val band = MockBand(mutableMapOf("/user/hub/a00.f3x" to alpha, "/user/hub/a01.f3x" to beta))
        val caches = FakeCaches().apply { apps = MutableList<BandInstall.Slot?>(16) { null }.also { it[0] = slotOf(alpha, "Alpha"); it[1] = BandInstall.Slot("Gamma", 99, "0".repeat(64)) } }
        val r = run(BandDataCheck(caches), band, BandSection.APPS).reports.single()
        assertEquals(BandDataCheck.Verdict.FIXED, r.verdict); assertEquals(1, r.differences)
        assertEquals("Band apps: 1 slot differed, fixed", r.line())
        assertEquals("Beta", caches.apps!![1]!!.name); assertEquals(slotOf(beta, "Beta"), caches.apps!![1])
        assertEquals(listOf("apps"), caches.saved)
        noWrites(band)
        assertEquals(16, band.log.count { it.startsWith("061/user/hub/") })      // every slot read, none trusted
    }

    @Test fun anIdenticalHubTableIsOkAndStillRefreshedAndTheHubOrderIsTaken() {
        val band = MockBand(mutableMapOf("/user/hub/a00.f3x" to alpha, "/user/hub/a01.f3x" to beta, BandInstall.HUB_ORDER to BandInstall.encodeHubOrder(listOf(1, 0))))
        val caches = FakeCaches().apply { apps = MutableList<BandInstall.Slot?>(16) { null }.also { it[0] = slotOf(alpha, "Alpha"); it[1] = slotOf(beta, "Beta") }; order = listOf("Alpha", "Beta", "NotInstalled") }
        val r = run(BandDataCheck(caches), band, BandSection.APPS).reports.single()
        assertEquals(BandDataCheck.Verdict.FIXED, r.verdict)      // the order on the band is Beta, Alpha
        assertEquals("the hub order differed, fixed", r.detail)
        assertEquals(listOf("Beta", "Alpha"), caches.order)
        val again = run(BandDataCheck(caches), band, BandSection.APPS).reports.single()
        assertEquals(BandDataCheck.Verdict.OK, again.verdict); assertEquals("OK, 2 apps", again.detail)
        noWrites(band)
    }

    @Test fun anUnsavedHubOrderOnTheScreenIsKept() {
        val band = MockBand(mutableMapOf("/user/hub/a00.f3x" to alpha, "/user/hub/a01.f3x" to beta))
        val caches = FakeCaches().apply { orderDirty = true; order = listOf("Beta", "Alpha") }
        val r = run(BandDataCheck(caches), band, BandSection.APPS).reports.single()
        assertEquals(listOf("Beta", "Alpha"), caches.order)
        assertTrue(r.detail, "kept" in r.detail || r.verdict == BandDataCheck.Verdict.OK)
    }

    @Test fun aReadFailureIsReportedAndTheCopyIsUntouched() {
        val band = MockBand(readReplyOverride = "ERROR")
        val old = List<BandInstall.Slot?>(16) { null }.toMutableList().also { it[0] = slotOf(alpha, "Alpha") }
        val caches = FakeCaches().apply { apps = old; tiles = listOf(0, 6, 255, 255, 255); mapNames = listOf("A", null, null, null) }
        val result = run(BandDataCheck(caches), band, BandSection.APPS, BandSection.TILES, BandSection.MAPS)
        assertTrue(result.reports.all { it.verdict == BandDataCheck.Verdict.FAILED })
        assertTrue(result.reports.none { it.busy })
        assertTrue(caches.saved.isEmpty()); assertSame(old, caches.apps); assertEquals(listOf(0, 6, 255, 255, 255), caches.tiles)
        noWrites(band)
    }

    @Test fun anInvalidConfigFileFailsThatSectionOnlyAndOthersStillRun() {
        val band = MockBand(mutableMapOf(BandInstall.TILES_CFG to ByteArray(13), BandInstall.SHORTCUTS_CFG to shortcutsCfgFile(2, 255, 255, 255, 255, 255, 255, 255)))
        val caches = FakeCaches().apply { tiles = listOf(0, 6, 255, 255, 255); shortcuts = List(8) { 255 } }
        val reports = run(BandDataCheck(caches), band, BandSection.TILES, BandSection.SHORTCUTS).reports
        assertEquals(BandDataCheck.Verdict.FAILED, reports[0].verdict)
        assertEquals(BandDataCheck.Verdict.FIXED, reports[1].verdict); assertEquals(1, reports[1].differences)
        assertEquals(listOf(0, 6, 255, 255, 255), caches.tiles); assertEquals(2, caches.shortcuts!![0])
    }

    @Test fun missingConfigFilesReadAsTheBandsDefaultsAndUnsavedEditsAreKept() {
        val band = MockBand()
        val caches = FakeCaches().apply { tiles = listOf(0, 6, 255, 255, 255); shortcuts = listOf(1, 255, 255, 255, 255, 255, 255, 255); shortcutsDirty = true }
        val reports = run(BandDataCheck(caches), band, BandSection.TILES, BandSection.SHORTCUTS).reports
        assertEquals(BandDataCheck.Verdict.OK, reports[0].verdict); assertTrue(reports[0].detail, "defaults" in reports[0].detail)
        assertEquals(1, caches.shortcuts!![0]); assertFalse("shortcuts" in caches.saved)      // the draft on the screen stays
        assertTrue(reports[1].detail, "unsaved" in reports[1].detail)
    }

    @Test fun musicSongsThatDifferAreCountedAndTheListIsReplaced() {
        val band = MockBand(mutableMapOf("/user/appdata/music/t000.f3sb" to header("One"), "/user/appdata/music/t001.f3sb" to header("Two")))
        val real = MusicBand.list(client(band), pause = { })
        val old = listOf(real[0], MusicBand.parse(1, header("Other"), header("Other").size.toLong()))
        val caches = FakeCaches().apply { music = MusicBandCache.Snapshot(old, 5L, stale = true) }
        val r = run(BandDataCheck(caches), band, BandSection.MUSIC).reports.single()
        assertEquals("Music songs: 1 song differed, fixed", r.line())
        assertEquals("Two", caches.music!!.slots[1].track!!.title); assertFalse(caches.music!!.stale)
        noWrites(band)
    }

    @Test fun anIdenticalMusicListIsOkAndAStaleMarkIsCleared() {
        val band = MockBand(mutableMapOf("/user/appdata/music/t000.f3sb" to header("One")))
        val caches = FakeCaches().apply { music = MusicBandCache.Snapshot(MusicBand.list(client(band), pause = { }), 5L, stale = true) }
        val r = run(BandDataCheck(caches), band, BandSection.MUSIC).reports.single()
        assertEquals(BandDataCheck.Verdict.OK, r.verdict); assertTrue(r.detail, "no longer marked" in r.detail)
        assertEquals(listOf("music"), caches.saved)
    }

    @Test fun missingPlaylistFileIsDistinctFromAnInitializedEmptyCatalog() {
        val caches = FakeCaches()
        val band = MockBand(mutableMapOf())
        run(BandDataCheck(caches), band, BandSection.PLAYLISTS)
        assertEquals(null, caches.playlists)
        assertTrue("playlists" in caches.saved)

        val initialized = MockBand(mutableMapOf(MusicPlaylists.PATH to MusicPlaylists.encode(emptyList())))
        run(BandDataCheck(caches), initialized, BandSection.PLAYLISTS)
        assertEquals(emptyList<MusicPlaylists.ListEntry>(), caches.playlists)
    }

    @Test fun playlistMembersThatNoLongerMatchTheirSongNeedAttentionAndNothingIsWritten() {
        val good = MusicPlaylists.fingerprint(0, header("One").copyOf(4096))      // the mock serves 1,000-byte blocks, so a listing carries no fingerprint; the member is judged by the slot being a song
        val lists = listOf(MusicPlaylists.ListEntry("Mix", listOf(good, MusicPlaylists.Entry(0, 1, 2).copy(slot = 3))))
        val band = MockBand(mutableMapOf("/user/appdata/music/t000.f3sb" to header("One"), MusicPlaylists.PATH to MusicPlaylists.encode(lists)))
        val caches = FakeCaches()
        val r = run(BandDataCheck(caches), band, BandSection.MUSIC, BandSection.PLAYLISTS)
        assertEquals(BandDataCheck.Verdict.OK, r.reports[0].verdict)
        val p = r.reports[1]
        assertEquals(BandDataCheck.Verdict.ATTENTION, p.verdict); assertEquals(1, p.differences)
        assertEquals(lists, caches.playlists)
        noWrites(band)
    }

    @Test fun mapSlotNamesAreReadWithoutWritingAGuard() {
        val index = MapSlots.encode(listOf(MapSlots.Entry(1, 100, 2, "Hill"), null, MapSlots.Entry(3, 50, 4, "Park"), null))
        val band = MockBand(mutableMapOf(MapSlots.PATH to index))
        val caches = FakeCaches().apply { mapNames = listOf("Hill", "Old", null, null) }
        val r = run(BandDataCheck(caches), band, BandSection.MAPS).reports.single()
        assertEquals(BandDataCheck.Verdict.FIXED, r.verdict); assertEquals(2, r.differences)
        assertEquals(listOf("Hill", null, "Park", null), caches.mapNames)
        assertEquals(1, band.log.count { it.startsWith("061") }); noWrites(band)
    }

    @Test fun faceAndLibrariesAreCheckedAndAStalePushRecordIsDropped() {
        val lib = BandLibs.CATALOG.first { it.id == "kbddict" }
        val data = ByteArray(40) { it.toByte() }
        val band = MockBand(mutableMapOf(lib.path to data.copyOf().also { it[0] = 9 }))
        val caches = FakeCaches().apply { face = 3; libs = mapOf("kbddict" to BandLibs.Record("kbddict", BandInstall.sha256(data), data.size, 1L)) }
        val reports = run(BandDataCheck(caches), band, BandSection.FACE, BandSection.LIBS).reports
        assertEquals("the face changed from 3 to 7, picture updated", reports[0].detail)
        assertEquals(BandDataCheck.Verdict.FIXED, reports[1].verdict); assertTrue(caches.libs.isEmpty())
        noWrites(band)
    }

    @Test fun cancelStopsAtTheNextFileAndTheRestIsReportedAsNotChecked() {
        val band = MockBand(mutableMapOf("/user/hub/a00.f3x" to alpha))
        var calls = 0
        val check = BandDataCheck(FakeCaches(), between = { calls++; if (calls > 3) throw BandDataCheck.Cancelled() })
        val result = run(check, band, BandSection.APPS, BandSection.TILES, BandSection.MAPS)
        assertEquals("Stopped before every section was checked.", result.interrupted)
        assertTrue(result.reports.any { it.verdict == BandDataCheck.Verdict.SKIPPED })
        assertEquals(BandSection.values().filter { it in setOf(BandSection.APPS, BandSection.TILES, BandSection.MAPS) }, result.reports.map { it.section })
        noWrites(band)
    }

    @Test fun anotherTasksYieldPausesTheCheckWithoutFailingIt() {
        val check = BandDataCheck(FakeCaches(), between = { if (it != null) throw LinkGate.Yield() })
        val result = run(check, MockBand(), BandSection.TILES, BandSection.MAPS)
        assertTrue(result.interrupted!!.startsWith("Paused")); assertTrue(result.reports.all { it.verdict == BandDataCheck.Verdict.SKIPPED })
    }

    @Test fun aHeldLinkIsReportedAsBusyNotAsAFailureOfTheBand() {
        val caches = FakeCaches().apply { tiles = listOf(0, 6, 255, 255, 255) }
        val result = BandDataCheck(caches).run(listOf(BandSection.TILES), { throw LinkException(SyncError.BAND_BUSY, "held by Tiles") })
        assertTrue(result.reports.single().busy); assertEquals(BandDataCheck.Verdict.FAILED, result.reports.single().verdict)
        assertTrue(caches.saved.isEmpty())
    }

    @Test fun onlyTheTickedSectionTouchesTheBandAndProgressRunsToTheEnd() {
        val band = MockBand(mutableMapOf(BandInstall.TILES_CFG to tilesCfgFile(0, 6, 255, 255, 255)))
        val steps = ArrayList<Int>()
        run(BandDataCheck(FakeCaches()), band, BandSection.TILES) { p, _ -> steps += p }
        assertEquals(listOf("061/user/tiles.cfg"), band.log.filter { it.startsWith("061") }.map { it.trimEnd('\u0000') })
        assertEquals(steps.sorted(), steps); assertEquals(100, steps.last())
    }

    @Test fun differenceCountersComparingTablesAndSongs() {
        assertEquals(0, BandDataCheck.tableDifferences(List(16) { null }, List(16) { null }))
        assertEquals(1, BandDataCheck.tableDifferences(listOf(BandInstall.Slot("A", 1, null)), listOf(BandInstall.Slot("A", 2, null))))
        val emptyMarker = MusicBand.parse(0, MusicBand.TOMBSTONE, 8)
        assertEquals(0, BandDataCheck.musicDifferences(listOf(emptyMarker), emptyList()))      // a cleared slot at the end is the same as no file
        assertEquals(1, BandDataCheck.musicDifferences(listOf(MusicBand.parse(0, header("A"), header("A").size.toLong())), emptyList()))
    }

    @Test fun aHintedInstallWhoseSlotIsNotAsCachedIsReportedAsDesyncAndAMatchingOneIsNot() {
        val onBand = f3xFile("Alpha", seed = 1); val newer = f3xFile("Alpha", seed = 5)
        val hint = MutableList<BandInstall.Slot?>(16) { null }.also { it[0] = slotOf(onBand, "Alpha") }
        val ok = BandApps.installAndList(client(MockBand(mutableMapOf("/user/hub/a00.f3x" to onBand))), newer, null, false, { }, hint, reread = false)
        assertFalse(ok.desync); assertFalse(ok.fresh)
        val other = f3xFile("Alpha", seed = 9)      // another tool wrote another build into the slot behind the phone's back
        val bad = BandApps.installAndList(client(MockBand(mutableMapOf("/user/hub/a00.f3x" to other))), newer, null, false, { }, hint, reread = false)
        assertTrue(bad.desync)
        val removed = BandApps.removeAndList(client(MockBand(mutableMapOf("/user/hub/a00.f3x" to other))), 0, { }, hint)
        assertTrue(removed.desync)
        val scanned = BandApps.installAndList(client(MockBand(mutableMapOf("/user/hub/a03.f3x" to other))), newer, null, false, { }, hint, reread = false)
        assertFalse(scanned.desync); assertTrue(scanned.fresh)      // a full scan is the truth: nothing is in doubt afterwards
    }
}
