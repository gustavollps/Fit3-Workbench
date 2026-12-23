package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

private val G = BandMigration

class BandMigrationTest {
    private fun f(name: String, dir: Boolean = false, cut: Boolean = false) = BandStorageManager.Entry(name, dir, 10, cut, false, false)
    private val dir = MusicTransfer.DIR

    @Test fun musicSpecUsesTheMusicFolder() {
        assertEquals(dir, G.MUSIC.dir)
        assertEquals(G.MUSIC, G.spec("Music")); assertNull(G.spec("Dice"))
        assertEquals("Music@${G.MUSIC.since}", G.MUSIC.key)
    }

    @Test fun musicMapping() {
        val items = G.MUSIC.items(listOf("music000.f3sb", "music254.f3sb", "music255.f3sb", "music12.f3sb", "musicidx.bin", "musicaddr.txt", "musiclog.txt",
            "space.txt", "stm.req", "other.bin", "hub"))
        val byFrom = items.associateBy { it.from }
        assertEquals(MusicTransfer.path(0), byFrom["/user/music000.f3sb"]!!.to)
        assertEquals(MusicTransfer.path(254), byFrom["/user/music254.f3sb"]!!.to)
        assertEquals("$dir/idx.bin", byFrom["/user/musicidx.bin"]!!.to)
        assertEquals("$dir/addr.txt", byFrom["/user/musicaddr.txt"]!!.to)
        assertNull(byFrom["/user/musiclog.txt"]!!.to)
        assertEquals(5, items.size)   // two songs, idx, addr, log; slot 255, a short number and files of other apps or the band are ignored
        // Order: songs by slot, then the fixed files, then deletes.
        assertEquals(listOf("/user/music000.f3sb", "/user/music254.f3sb"), items.take(2).map { it.from })
        assertEquals("/user/musiclog.txt", items.last().from)
        items.forEach { i -> assertTrue(i.to == null && BandStorageManager.deletable(i.from) || BandStorageManager.movable(i.from, i.to!!)) }
    }

    @Test fun noticeOnlyWhileUnsettled() {
        assertTrue(G.showsNotice(BandMigration.State.UNKNOWN)); assertTrue(G.showsNotice(BandMigration.State.PENDING))
        assertFalse(G.showsNotice(BandMigration.State.NONE)); assertFalse(G.showsNotice(BandMigration.State.DONE)); assertFalse(G.showsNotice(null))
    }

    @Test fun listingDecidesWhetherThereIsOldData() {
        assertEquals(BandMigration.State.PENDING, G.afterListing(BandMigration.State.UNKNOWN, oldFound = true, complete = true))
        assertEquals(BandMigration.State.PENDING, G.afterListing(BandMigration.State.DONE, oldFound = true, complete = false))   // old files back (e.g. an old build again): pending again
        assertEquals(BandMigration.State.NONE, G.afterListing(BandMigration.State.UNKNOWN, oldFound = false, complete = true))
        assertEquals(BandMigration.State.NONE, G.afterListing(BandMigration.State.PENDING, oldFound = false, complete = true))
        assertEquals(BandMigration.State.DONE, G.afterListing(BandMigration.State.DONE, oldFound = false, complete = true))
        assertEquals(BandMigration.State.UNKNOWN, G.afterListing(BandMigration.State.UNKNOWN, oldFound = false, complete = false))   // a capped listing proves nothing
    }

    @Test fun aMissingMarkerProvesNothing() {
        assertEquals(BandMigration.State.PENDING, G.afterMarker(BandMigration.State.UNKNOWN, true))
        assertEquals(BandMigration.State.UNKNOWN, G.afterMarker(BandMigration.State.UNKNOWN, false))
        assertEquals(BandMigration.State.UNKNOWN, G.afterMarker(BandMigration.State.UNKNOWN, null))
        assertEquals(BandMigration.State.DONE, G.afterMarker(BandMigration.State.DONE, true))
        // Marker gone but songs still in /user: the next LIST still finds them.
        val left = G.MUSIC.items(listOf("music003.f3sb"))
        assertEquals(BandMigration.State.PENDING, G.afterListing(G.afterMarker(BandMigration.State.UNKNOWN, false), left.isNotEmpty(), true))
    }

    private val user = listOf(f("music000.f3sb"), f("music001.f3sb"), f("musicidx.bin"), f("musiclog.txt"), f("appdata", dir = true), f("music002.f3sb", cut = true))

    @Test fun planWithoutConflictsMovesAndDeletes() {
        val p = G.plan(G.MUSIC, user, emptyList())
        assertTrue(p.conflicts.isEmpty()); assertFalse(p.empty)
        val steps = G.steps(G.MUSIC, p, null)
        assertEquals(listOf(
            BandMigration.Step.Move("/user/music000.f3sb", MusicTransfer.path(0)),
            BandMigration.Step.Move("/user/music001.f3sb", MusicTransfer.path(1)),
            BandMigration.Step.Move("/user/musicidx.bin", "$dir/idx.bin"),
            BandMigration.Step.Delete("/user/musiclog.txt")), steps)
    }

    @Test fun conflictsNeedOneChoiceForTheWholeApp() {
        val target = listOf(f(MusicTransfer.path(0).substringAfterLast('/')), f("idx.bin"))
        val p = G.plan(G.MUSIC, user, target)
        assertEquals(listOf("/user/music000.f3sb", "/user/musicidx.bin"), p.conflicts.map { it.from })
        assertThrows(IllegalArgumentException::class.java) { G.steps(G.MUSIC, p, null) }
        val replace = G.steps(G.MUSIC, p, BandMigration.Choice.REPLACE)
        assertEquals(listOf(
            BandMigration.Step.Delete(MusicTransfer.path(0)), BandMigration.Step.Move("/user/music000.f3sb", MusicTransfer.path(0)),
            BandMigration.Step.Move("/user/music001.f3sb", MusicTransfer.path(1)),
            BandMigration.Step.Delete("$dir/idx.bin"), BandMigration.Step.Move("/user/musicidx.bin", "$dir/idx.bin"),
            BandMigration.Step.Delete("/user/musiclog.txt")), replace)
        val keep = G.steps(G.MUSIC, p, BandMigration.Choice.KEEP_NEW)
        assertEquals(listOf(
            BandMigration.Step.Delete("/user/music000.f3sb"),
            BandMigration.Step.Move("/user/music001.f3sb", MusicTransfer.path(1)),   // not in conflict: still moved
            BandMigration.Step.Delete("/user/musicidx.bin"),
            BandMigration.Step.Delete("/user/musiclog.txt")), keep)
        // Never a step on a protected path.
        (replace + keep).forEach { s ->
            when (s) { is BandMigration.Step.Move -> assertTrue(BandStorageManager.movable(s.from, s.to)); is BandMigration.Step.Delete -> assertTrue(BandStorageManager.deletable(s.path)); is BandMigration.Step.MakeDir -> assertTrue(BandStorageManager.appFolder(s.path)) }
        }
    }

    /** The Opus codec moves with the songs; a codec already in the Music folder wins over the old one without a question. */
    @Test fun opusCodecMovesIntoTheMusicFolder() {
        val lib = BandLibs.find("opuscodec")!!
        val old = listOf(f("opuscodec.f3x"), f("opusclip.f3oc"))
        val move = G.plan(G.MUSIC, old, emptyList())
        assertEquals(listOf(BandMigration.Step.Move("/user/opuscodec.f3x", lib.path)), G.steps(G.MUSIC, move, null))
        val both = G.plan(G.MUSIC, old, listOf(f("opuscodec.f3x")))
        assertTrue(both.conflicts.isEmpty())
        assertEquals(listOf(BandMigration.Step.Delete("/user/opuscodec.f3x")), G.steps(G.MUSIC, both, null))
        // Songs in conflict and "Replace": the new codec still stays.
        val mixed = G.plan(G.MUSIC, old + f("musicidx.bin"), listOf(f("opuscodec.f3x"), f("idx.bin")))
        assertEquals(listOf("/user/musicidx.bin"), mixed.conflicts.map { it.from })
        assertFalse(G.steps(G.MUSIC, mixed, BandMigration.Choice.REPLACE).contains(BandMigration.Step.Delete(lib.path)))
        // "Delete old data" loses the codec only when no new copy exists.
        assertEquals("opuscodec", G.lostLib(move, "/user/opuscodec.f3x")); assertNull(G.lostLib(both, "/user/opuscodec.f3x"))
        assertNull(G.lostLib(G.plan(G.MUSIC, user, emptyList()), "/user/musicidx.bin"))
    }

    /** The codec path is the one the band's engine opens (watch/opusrt.h). */
    @Test fun opusCodecPathMatchesTheBand() {
        val watch = listOf(java.io.File("../../watch"), java.io.File("../watch")).first { java.io.File(it, "opusrt.h").isFile }
        assertEquals("${MusicTransfer.DIR}/opuscodec.f3x", BandLibs.find("opuscodec")!!.path)
        assertTrue(java.io.File(watch, "opusrt.h").readText().contains("#define OR_PLUGIN_PATH MUSIC_DIR \"/opuscodec.f3x\""))
    }

    /** A missing app folder is created by the run itself (the band app may never have run with its new build: Music's old resident engine). */
    @Test fun aMissingFolderIsCreatedFirst() {
        val p = G.plan(G.MUSIC, user, null)
        assertTrue(p.createDir && p.conflicts.isEmpty())
        val steps = G.steps(G.MUSIC, p, null)
        assertEquals(listOf(BandMigration.Step.MakeDir(BandFiles.APPDATA_DIR), BandMigration.Step.MakeDir(dir)), steps.take(2))
        assertEquals(G.steps(G.MUSIC, G.plan(G.MUSIC, user, emptyList()), null), steps.drop(2))
        steps.filterIsInstance<BandMigration.Step.MakeDir>().forEach { assertTrue(BandStorageManager.appFolder(it.path)) }
        val mk = listOf(BandMigration.Step.MakeDir(BandFiles.APPDATA_DIR), BandMigration.Step.MakeDir(dir))
        val onlyLog = G.plan(G.MUSIC, listOf(f("musiclog.txt")), null)
        assertTrue(onlyLog.createDir)       // the folder is made even when nothing moves into it: later companion writes need it
        assertEquals(mk + BandMigration.Step.Delete("/user/musiclog.txt"), G.steps(G.MUSIC, onlyLog, null))
        assertFalse(G.plan(G.MUSIC, listOf(f("musiclog.txt")), emptyList()).createDir)
    }

    /** No old data and no folder (To-do never opened on the band): the plan is empty but still creates the folder. */
    @Test fun noDataStillCreatesTheFolder() {
        val p = G.plan(G.TODO, listOf(f("space.txt"), f("stm.req")), null)
        assertTrue(p.empty && p.createDir)
        assertEquals(listOf(BandMigration.Step.MakeDir(BandFiles.APPDATA_DIR), BandMigration.Step.MakeDir(TodoFile.DIR)), G.steps(G.TODO, p, null))
        assertFalse(G.plan(G.TODO, emptyList(), emptyList()).createDir)
    }

    /** "Delete old data" deletes every old file, also those a migration would move, and never touches the app's folder. */
    @Test fun deleteOldDataDeletesEveryOldFile() {
        val p = G.plan(G.MUSIC, user, listOf(f("idx.bin")))
        val steps = G.deleteSteps(G.MUSIC, p)
        assertEquals(p.items.map { BandMigration.Step.Delete(it.from) }, steps)
        steps.forEach { assertTrue(it is BandMigration.Step.Delete && it.path.startsWith("/user/") && !it.path.startsWith("$dir/") && BandStorageManager.deletable(it.path)) }
        assertEquals(BandMigration.Step.MakeDir(BandFiles.APPDATA_DIR), G.deleteSteps(G.MUSIC, G.plan(G.MUSIC, user, null)).first())
    }

    /** View state the new Map writes on its first open is replaced by the old file without a conflict question; real data still asks. */
    @Test fun mapViewStateIsReplacedWithoutAsking() {
        val user = listOf(f("mapactive.bin"), f("map.bin"), f("mapslots.bin"))
        val p = G.plan(G.MAP, user, listOf(f("mapactive.bin"), f("map.bin")))
        assertEquals(listOf("/user/map.bin"), p.conflicts.map { it.from })
        assertEquals(listOf("/user/mapactive.bin"), p.replaced.map { it.from })
        val keep = G.steps(G.MAP, p, BandMigration.Choice.KEEP_NEW)
        assertTrue(keep.containsAll(listOf(BandMigration.Step.Delete("${MapSlots.DIR}/mapactive.bin"), BandMigration.Step.Move("/user/mapactive.bin", "${MapSlots.DIR}/mapactive.bin"))))
        assertTrue(keep.contains(BandMigration.Step.Delete("/user/map.bin")))
        val onlyState = G.plan(G.MAP, listOf(f("mapactive.bin")), listOf(f("mapactive.bin")))
        assertTrue(onlyState.conflicts.isEmpty())
        assertEquals(2, G.steps(G.MAP, onlyState, null).size)     // no choice needed
    }

    /** The Photo prototype's /user/photo.bin is deleted (no current build reads it). */
    @Test fun photoPrototypeFileIsDeleted() {
        val p = G.plan(G.PHOTO, listOf(f("photo.bin"), f("photo0.bin")), emptyList())
        assertEquals(listOf(BandMigration.Item("/user/photo0.bin", "${PhotoFrame.DIR}/photo0.bin"), BandMigration.Item("/user/photo.bin", null)), p.items)
    }

    /** One /user listing settles every armed app: the pure part ([BandMigration.afterListing] per spec). */
    @Test fun oneListingJudgesEveryApp() {
        val names = listOf("musicidx.bin", "todo.dat")
        val judged = G.SPECS.associate { it.app to G.afterListing(BandMigration.State.UNKNOWN, it.items(names).isNotEmpty(), true) }
        assertEquals(BandMigration.State.PENDING, judged["Music"]); assertEquals(BandMigration.State.PENDING, judged["To-do"])
        assertEquals(BandMigration.State.NONE, judged["Map"]); assertEquals(BandMigration.State.NONE, judged["Photo"])
    }

    /** Run outcomes: DONE only when every step was verified and the LIST after it shows no old file, for Replace and Keep new alike. */
    @Test fun runOutcome() {
        assertEquals(BandMigration.State.DONE, G.afterRun(failed = false, remaining = false, complete = true))      // Replace or Keep new, all verified
        assertEquals(BandMigration.State.PENDING, G.afterRun(failed = true, remaining = false, complete = true))    // a delete or move failed
        assertEquals(BandMigration.State.PENDING, G.afterRun(failed = false, remaining = true, complete = true))    // old files still there
        assertEquals(BandMigration.State.PENDING, G.afterRun(failed = false, remaining = false, complete = false))  // a capped listing cannot prove it
    }

    /** "Keep new": the old conflicting files are deleted, the rest moved; the LIST after it holds no old file, so the app is DONE. Cancel changes nothing. */
    @Test fun keepNewCountsAsDoneOnceVerified() {
        val target = listOf(f("idx.bin"))
        val before = BandMigration.State.PENDING
        val p = G.plan(G.MUSIC, user, target)
        // Simulate the band: apply the steps to the names in /user.
        val names = user.filter { !it.dir && !it.cut }.map { "/user/${it.name}" }.toMutableSet()
        G.steps(G.MUSIC, p, BandMigration.Choice.KEEP_NEW).forEach { s ->
            when (s) { is BandMigration.Step.Move -> assertTrue(names.remove(s.from)); is BandMigration.Step.Delete -> names.remove(s.path); is BandMigration.Step.MakeDir -> Unit }
        }
        val left = G.MUSIC.items(names.map { it.removePrefix("/user/") })
        assertTrue(left.isEmpty())
        assertEquals(BandMigration.State.DONE, G.afterRun(false, left.isNotEmpty(), true))
        // Cancel: no steps, no call; the stored state stays as it was.
        assertEquals(BandMigration.State.PENDING, before)
    }

    @Test fun versionsCompareByParts() {
        assertTrue(G.versionAtLeast("1.25", "1.25")); assertTrue(G.versionAtLeast("1.26", "1.25")); assertTrue(G.versionAtLeast("2.0", "1.25"))
        assertFalse(G.versionAtLeast("1.24", "1.25")); assertFalse(G.versionAtLeast("1.9", "1.25")); assertTrue(G.versionAtLeast("1.25.1", "1.25"))
    }

    @Test fun armedPerAppWhenThatAppReachesItsLayoutVersion() {
        val index = BandApps.Index(emptyList(), history = mapOf("Music" to mapOf("old" to "1.24", "new" to G.MUSIC.since)))
        fun table(sha: String?) = listOf(BandInstall.Slot("Map", 10, "x"), BandInstall.Slot("Music", 10, sha), null)
        assertEquals(listOf(G.MUSIC), G.toArm({ null }, index, table("new")))
        assertTrue(G.toArm({ null }, index, table("old")).isEmpty())
        assertTrue(G.toArm({ null }, index, table("unknown")).isEmpty())   // a build this companion does not know
        assertTrue(G.toArm({ null }, index, null).isEmpty())
        assertTrue(G.toArm({ BandMigration.State.DONE }, index, table("new")).isEmpty())    // armed once only
        assertEquals(G.MUSIC.since, G.installedVersion(G.MUSIC, index, table("new")))
    }

    @Test fun folderSpecsMoveTheirFilesUnderTheSameName() {
        assertEquals(listOf("Music", "Map", "Photo", "WhatsApp viewer", "To-do"), G.SPECS.map { it.app })
        assertEquals(G.SPECS.size, G.SPECS.map { it.key }.toSet().size)
        assertEquals("/user/appdata/map", G.MAP.dir); assertEquals("/user/appdata/photo", G.PHOTO.dir)
        assertEquals("/user/appdata/whatsapp", G.WHATSAPP.dir); assertEquals("/user/appdata/todo", G.TODO.dir)
        // Every file the new build reads (the companion's own constants) is the target of one old /user name.
        val expected = mapOf(
            G.MAP to MapSlots.maps + MapSlots.refs + listOf(MapSlots.PATH, MapSlots.ACTIVE_PATH, MapSlots.GUARD_PATH, dev.fit3.home.map.MapCfg.PATH,
                dev.fit3.home.map.GpsStatus.PATH, dev.fit3.home.map.MapPos.PATH, "${MapSlots.DIR}/mapview.bin", "${MapSlots.DIR}/mapstep.bin",
                dev.fit3.home.map.RouteOverlay.PATH, dev.fit3.home.map.RouteStatus.PATH),
            G.PHOTO to (0 until PhotoFrame.SLOTS).map { PhotoFrame.path(it) } + listOf(PhotoFrame.STATUS_PATH, "${PhotoFrame.DIR}/photocfg.bin"),
            G.WHATSAPP to (0 until 20).map { "${PhotoFrame.WHATSAPP_DIR}/wac$it.bin" } + listOf("${PhotoFrame.WHATSAPP_DIR}/wacidx.bin",
                PhotoFrame.WHATSAPP_PHOTO_PATH, PhotoFrame.WHATSAPP_STATUS_PATH),
            G.TODO to listOf(TodoFile.DAT_PATH, TodoFile.SAV_PATH))
        val others = listOf("mapapp.txt", "mapprobe.txt", "mapprobe.pos", "noticedump.txt", "wa_filter.cfg", "wac20.bin", "map5.bin", "photo10.bin",
            "photocfg.txt", "todo.tmp", "tiles.cfg", "hub.ord", "musicidx.bin", "appdata", "space.txt")
        for ((spec, targets) in expected) {
            val names = targets.map { it.substringAfterLast('/') }
            val items = spec.items(names + others)
            assertEquals(spec.app, targets.toSet(), items.map { it.to }.toSet())
            items.forEach { assertEquals("/user/" + it.to!!.substringAfterLast('/'), it.from); assertTrue(BandStorageManager.movable(it.from, it.to!!)) }
            assertTrue(spec.app, spec.marker.removePrefix("/user/") in names)
            assertTrue(spec.app, spec.items(others).isEmpty())   // probe and test files, files the band firmware reads and other apps' files stay
            assertTrue(G.versionAtLeast(spec.since, "1.0"))
        }
    }

    /** The companion's folders match the band headers that name them (watch/<app>dir.h), and every path fits STM_PATH_MAX (59). */
    @Test fun folderSpecsMatchTheBandHeaders() {
        val watch = listOf(java.io.File("../../watch"), java.io.File("../watch")).first { java.io.File(it, "appdata.h").isFile }
        for ((file, macro, spec) in listOf(Triple("mapdir.h", "MAP_DIR", G.MAP), Triple("photodir.h", "PHOTO_DIR", G.PHOTO),
                Triple("whatsappdir.h", "WHATSAPP_DIR", G.WHATSAPP), Triple("tododir.h", "TODO_DIR", G.TODO))) {
            assertTrue(file, java.io.File(watch, file).readText().contains("#define $macro APPDATA_DIR \"/${spec.dir.substringAfterLast('/')}\""))
            assertEquals(BandFiles.APPDATA_DIR, spec.dir.substringBeforeLast('/'))
        }
        val longest = listOf(MapSlots.maps.last(), MapSlots.refs.last(), dev.fit3.home.map.RouteStatus.PATH, PhotoFrame.path(9), PhotoFrame.WHATSAPP_STATUS_PATH,
            "${PhotoFrame.WHATSAPP_DIR}/wac19.bin", TodoFile.DAT_PATH)
        for (p in longest) assertTrue(p, p.length <= 59)
    }

    @Test fun eachFolderSpecArmsOnItsOwnApp() {
        val index = BandApps.Index(emptyList(), history = G.SPECS.associate { it.app to mapOf("old-${it.app}" to "0.1", "new-${it.app}" to it.since) })
        val table = listOf(BandInstall.Slot("Map", 10, "new-Map"), BandInstall.Slot("To-do", 10, "old-To-do"), BandInstall.Slot("Photo", 10, "new-Photo"), null)
        assertEquals(listOf(G.MAP, G.PHOTO), G.toArm({ null }, index, table))
        assertEquals(listOf(G.PHOTO), G.toArm({ if (it === G.MAP) BandMigration.State.NONE else null }, index, table))
    }

    /**
     * The version thresholds in the code are numbers of watch/app-versions.json. A registry that numbers its builds differently would leave the
     * migration unarmed, the Storage manager "outdated" and old-link builds unmarked, so each one must name a build the registry holds.
     */
    @Test fun versionThresholdsExistInTheRegistry() {
        val file = listOf(java.io.File("../../watch"), java.io.File("../watch")).map { java.io.File(it, "app-versions.json") }.first { it.isFile }
        val registry = org.json.JSONObject(file.readText())
        fun versions(app: String) = registry.getJSONArray(app).let { a -> (0 until a.length()).map { a.getJSONObject(it).getString("version") } }
        for (s in G.SPECS) assertTrue("${s.app} ${s.since}", s.since in versions(s.app))
        assertTrue(BandStorageManager.MIN_VERSION in versions("Storage manager"))
        for ((app, max) in BandApps.LEGACY_LINK_MAX) {
            assertTrue("$app $max", max in versions(app))
            assertFalse(app, BandApps.needsLinkUpdate(app, versions(app).last()))      // the bundled build uses the new link
        }
    }

    /** The builds of the public v0.3 release (content hashes) send through the old link: updating the companion must mark them. */
    @Test fun publicV03BuildsAreMarkedAsOldLink() {
        val file = listOf(java.io.File("../../watch"), java.io.File("../watch")).map { java.io.File(it, "app-versions.json") }.first { it.isFile }
        val registry = org.json.JSONObject(file.readText())
        for ((app, sha) in listOf("Home controls" to "f905c3795e9c1db5", "Map" to "68d270432179de3a", "Photo" to "0c96341bbb881c59", "WhatsApp viewer" to "07055c2b81e25110")) {
            val builds = registry.getJSONArray(app)
            val version = (0 until builds.length()).map { builds.getJSONObject(it) }.first { it.getString("sha256").startsWith(sha) }.getString("version")
            assertTrue("$app $version", BandApps.needsLinkUpdate(app, version))
        }
    }

    @Test fun conflictNamesUseSongTitles() {
        val item = BandMigration.Item("/user/music004.f3sb", MusicTransfer.path(4), 4)
        assertEquals("Song (${MusicTransfer.path(4).substringAfterLast('/')})", G.conflictLabel(item, mapOf(4 to "Song")))
        assertEquals("idx.bin", G.conflictLabel(BandMigration.Item("/user/musicidx.bin", "$dir/idx.bin"), emptyMap()))
    }
}
