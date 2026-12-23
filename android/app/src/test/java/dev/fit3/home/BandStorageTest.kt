package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BandStorageTest {
    private val noPause: (Long) -> Unit = { }
    private fun client(b: MockBand) = BandFiles(b.input, b.output) { }

    @Test fun everyKnownPathIsReadableAndUnique() {
        assertEquals(BandStorage.FILES.size, BandStorage.FILES.map { it.path }.toSet().size)
        BandStorage.FILES.forEach { assertTrue(it.path, BandFileRead.allowed(it.path) && it.path.startsWith("/user/")) }
        assertEquals(BandInstall.SLOTS, BandStorage.FILES.count { it.group == BandStorage.Group.SLOTS })
    }

    @Test fun missingFilesAreDashesAndCountNothing() {
        val r = BandStorage.check({ _, _ -> null }, noPause)
        assertEquals(0L, r.total)
        assertTrue(r.entries.all { it.state == BandStorage.State.MISSING })
        assertTrue(r.render().contains("/user/hub/a00.f3x  -  (max 65536)"))
    }

    @Test fun readsSlotsAndFilesWithTotalsAndSubtotals() {
        val app = f3xFile("Home")
        val b = MockBand(mutableMapOf(
            "/user/hub/a00.f3x" to app, "/user/hub/a01.f3x" to BandInstall.TOMBSTONE,
            "/user/tiles.cfg" to tilesCfgFile(0, 6, 0xFF, 0xFF, 0xFF), TodoFile.DAT_PATH to ByteArray(100) { 1 }, "/user/probe.txt" to "hello".toByteArray()))
        val r = BandStorage.check(client(b), noPause)
        assertEquals((app.size + BandInstall.TOMBSTONE.size).toLong(), r.subtotal(BandStorage.Group.SLOTS))
        assertEquals(13L + 100, r.subtotal(BandStorage.Group.DATA))
        assertEquals(5L, r.subtotal(BandStorage.Group.PROBE))
        assertEquals(app.size + BandInstall.TOMBSTONE.size + 118L, r.total)
        val text = r.render()
        assertTrue(text, text.contains("/user/hub/a00.f3x  ${app.size} bytes  (max 65536)  (Home)"))
        assertTrue(text, text.contains("/user/hub/a01.f3x  8 bytes  (max 65536)  (not an app)"))
        assertTrue(text, text.contains("${TodoFile.DAT_PATH}  100 bytes  (max ${TodoFile.MAX_FILE})"))
        assertTrue(text, text.contains("Total read: ${r.total} bytes"))
        assertTrue(text, text.contains("Free space: not measured yet"))
        assertTrue(text, text.contains("R390_WEB_FOTA.bin"))
    }

    @Test fun countsEachMapSlotAndItsMetadata() {
        val files = mutableMapOf<String, ByteArray>()
        MapSlots.maps.forEachIndexed { i, path -> files[path] = ByteArray(100 + i) }
        MapSlots.refs.forEachIndexed { i, path -> files[path] = ByteArray(40 + i) }
        files[MapSlots.PATH] = ByteArray(MapSlots.SIZE)
        files[MapSlots.ACTIVE_PATH] = ByteArray(12)
        files[MapSlots.GUARD_PATH] = ByteArray(4)
        files["${MapSlots.DIR}/mapstep.bin"] = ByteArray(36)
        val report = BandStorage.check(client(MockBand(files)), noPause)
        assertEquals(files.values.sumOf { it.size.toLong() }, report.subtotal(BandStorage.Group.DATA))
        files.forEach { (path, data) ->
            val entry = report.entries.single { it.known.path == path }
            assertEquals(BandStorage.State.PRESENT, entry.state)
            assertEquals(data.size, entry.size)
        }
        assertEquals(files.values.sumOf { it.size.toLong() }, report.appDataBytes("Map"))
    }

    @Test fun appDataIncludesPersistentFilesEvenWithoutInstalledAppAndRejectsIncompleteReadings() {
        val report = BandStorage.check(client(MockBand(mutableMapOf(
            TodoFile.DAT_PATH to ByteArray(100), TodoFile.SAV_PATH to ByteArray(16),
            "/user/level.sav" to ByteArray(24), "/user/tilecap.bin" to ByteArray(40)))), noPause)
        assertEquals(116L, report.appDataBytes("To-do"))
        assertEquals(24L, report.appDataBytes("Level"))
        assertEquals(40, report.entries.single { it.known.path == "/user/tilecap.bin" }.size)
        val partial = BandStorage.Report(report.entries.filterNot { it.known.path == TodoFile.SAV_PATH })
        assertNull(partial.appDataBytes("To-do"))
        val over = BandStorage.check({ path, _ -> if (path == TodoFile.DAT_PATH) throw BandFiles.BandException("over the limit") else null }, noPause)
        assertNull(over.appDataBytes("To-do"))
    }

    @Test fun appOnlyCheckReadsOnlyRequestedFilesAndReportsPartialTotal() {
        val paths = BandStorage.appDataPaths("Map")
        val visited = mutableListOf<String>()
        val progress = mutableListOf<Pair<Int, Int>>()
        val report = BandStorage.check({ path, _ ->
            visited += path
            when (path) {
                MapSlots.maps[0] -> ByteArray(4096)
                MapSlots.maps[1] -> throw BandFiles.BandException("over the limit")
                else -> null
            }
        }, noPause, { done, total -> progress += done to total }, paths)
        assertEquals(paths, visited.toSet())
        assertEquals(paths.size, visited.size)
        assertEquals(paths.size to paths.size, progress.last())
        assertNull(report.appDataBytes("Map"))
        assertEquals(4096L, report.appDataKnownBytes("Map"))
    }

    @Test fun appDataRegistryUsesOnlyKnownFiles() {
        val apps = listOf("Map", "To-do", "Home controls", "Level", "Sets timer", "Shortcuts", "Storage manager", "Map probe", "Notice probe", "Notice dump", "Sensor probe", "ListProbe", "Flag probe", "Flag arm test", "GPS pin test", "GPS pin check", "Tick test", "Tick fault")
        val known = BandStorage.FILES.map { it.path }.toSet()
        apps.forEach { name ->
            val paths = BandStorage.appDataPaths(name)
            assertTrue(name, paths.isNotEmpty())
            assertTrue(name, known.containsAll(paths))
        }
    }

    @Test fun bundledDemoSavesAppearInTheirOwnAppAndStorageTotals() {
        val files = mapOf("/user/counter.sav" to ByteArray(8), "/user/tenis.sav" to ByteArray(132), "/user/mars.sav" to ByteArray(12))
        val report = BandStorage.check({ path, _ -> files[path] }, noPause)
        assertEquals(8L, report.appDataBytes("Counter"))
        assertEquals(132L, report.appDataBytes("Tennis Score"))
        assertEquals(12L, report.appDataBytes("Mars Production"))
        assertEquals(152L, report.total)
        assertTrue(BandStorage.appDataPaths("Dice").isEmpty())
    }

    @Test fun appDataPreviewsAreBoundedForLargeFiles() {
        val paths = setOf(MapSlots.maps[0], "/user/mapapp.txt")
        val r = BandStorage.check({ path, _ ->
            if (path.endsWith(".txt")) ByteArray(4000) { 'a'.code.toByte() } else ByteArray(9000) { it.toByte() }
        }, noPause, paths = paths)
        val binary = r.entries.single { it.known.path.endsWith("map.bin") }
        val text = r.entries.single { it.known.path.endsWith("mapapp.txt") }
        assertEquals(9000, binary.size)
        assertTrue(binary.preview!!.startsWith("00 01 02"))
        assertTrue(binary.preview!!.length < 120)
        assertTrue(text.preview!!.startsWith("aaaa"))
        assertTrue(text.preview!!.length <= 2050)
        assertTrue(text.preview!!.endsWith("…"))
        val restored = BandStorage.fromJson(BandStorage.toJson(r))!!
        assertEquals(binary.preview, restored.entries.single { it.known.path == binary.known.path }.preview)
        assertEquals(text.preview, restored.entries.single { it.known.path == text.known.path }.preview)
    }

    @Test fun anOverLimitFileIsReportedNotFatal() {
        val b = MockBand(mutableMapOf(MapSlots.maps[0] to ByteArray(BandStorage.MAP_MAX + 1), "/user/hub.ord" to ByteArray(32)))
        val r = BandStorage.check(client(b), noPause)
        assertEquals(BandStorage.State.OVER_LIMIT, r.entries.first { it.known.path == MapSlots.maps[0] }.state)
        assertEquals(BandStorage.State.PRESENT, r.entries.first { it.known.path == "/user/hub.ord" }.state)
        assertEquals(32L, r.total)
        assertTrue(r.render().contains("${MapSlots.maps[0]}  over limit  (max ${BandStorage.MAP_MAX})"))
        assertTrue(r.render().contains("Over limit (not counted): ${MapSlots.maps[0]}"))
    }

    @Test fun otherFailuresStopTheCheck() {
        assertThrows(BandFiles.BandException::class.java) { BandStorage.check({ _, _ -> throw BandFiles.BandException("invalid block while reading") }, noPause) }
    }

    @Test fun pausesBetweenFilesAndNeverWrites() {
        val pauses = ArrayList<Long>()
        BandStorage.check({ _, _ -> ByteArray(1) }, { pauses += it })
        assertEquals(BandStorage.FILES.size, pauses.size); assertTrue(pauses.all { it == 250L })
        pauses.clear(); BandStorage.check({ _, _ -> null }, { pauses += it })
        assertTrue(pauses.isEmpty())      // a missing file's answer is already followed by BandFiles.read's 300 ms quiet wait
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Home")))
        BandStorage.check(client(b), noPause)
        assertTrue(b.log.none { it.startsWith("33") || it == "300" })
    }

    @Test fun storageIsARemoteTask() {
        val r = BandRequest.of("t1", "STORAGE", null, null, null, false)
        assertEquals("STORAGE", r.action)
        assertThrows(IllegalArgumentException::class.java) { BandRequest.of("t1", "STORAGES", null, null, null, false) }
        assertThrows(IllegalArgumentException::class.java) { BandRequest.of("bad id", "STORAGE", null, null, null, false) }
        val b = MockBand(mutableMapOf("/user/hub/a02.f3x" to f3xFile("Todo")))
        val text = r.perform(client(b), { _, _ -> }, pause = noPause)
        assertTrue(text, text.contains("/user/hub/a02.f3x") && text.contains("(Todo)") && text.contains("Total read:"))
    }

    @Test fun spaceFileIsReadAndShownAndAppsListTheirSizeAndHash() {
        val app = f3xFile("Home")
        val sp = "SP1 1\nuser 104282240 127967232\nnand 10170160 127967232\n".toByteArray()
        val r = BandStorage.check(client(MockBand(mutableMapOf("/user/hub/a02.f3x" to app, BandSpace.PATH to sp))), noPause)
        assertEquals(BandSpace.Measure(1, BandSpace.Device(104282240, 127967232), BandSpace.Device(10170160, 127967232)), r.space)
        assertEquals(sp.size.toLong(), r.subtotal(BandStorage.Group.PROBE))
        val a = r.apps().single()
        assertEquals(2, a.slot); assertEquals("Home", a.name); assertEquals(app.size, a.size); assertEquals(BandInstall.sha256(app), a.sha256)
        assertTrue(r.render().contains("/user 99.4 MiB free of 122.0 MiB; /nand 9.6 MiB free of 122.0 MiB"))
        assertNull(BandStorage.check({ _, _ -> null }, noPause).space)
    }

    @Test fun reportSurvivesJson() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Home"), TodoFile.DAT_PATH to ByteArray(7), BandSpace.PATH to "SP1 0\nuser -1 -1\nnand 5 10\n".toByteArray()))
        val r = BandStorage.check(client(b), noPause)
        val back = BandStorage.fromJson(BandStorage.toJson(r))!!
        assertEquals(r.total, back.total); assertEquals(r.space, back.space); assertEquals(BandSpace.Measure(0, null, BandSpace.Device(5, 10)), back.space)
        assertEquals(r.apps().map { Triple(it.slot, it.name, it.sha256) }, back.apps().map { Triple(it.slot, it.name, it.sha256) })
        assertNull(BandStorage.fromJson(null)); assertNull(BandStorage.fromJson("{}")); assertNull(BandStorage.fromJson("nonsense"))
    }

    @Test fun progressCountsEveryFile() {
        val seen = ArrayList<Pair<Int, Int>>()
        BandStorage.check({ _, _ -> null }, noPause, { d, t -> seen += d to t })
        assertEquals(BandStorage.FILES.size, seen.size); assertEquals(BandStorage.FILES.size to BandStorage.FILES.size, seen.last())
    }
}
