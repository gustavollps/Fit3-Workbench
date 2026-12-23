package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

private fun slotOf(name: String?, size: Int = 10, sha: String? = "x") = BandInstall.Slot(name, size, sha)

class BandAppsTest {
    private fun client(b: MockBand) = BandFiles(b.input, b.output) { }
    private val noPause: (Long) -> Unit = { }
    private fun entryOf(name: String, data: ByteArray, kind: String = "app", file: String = "a.f3x") =
        """{"file":"$file","name":"$name","size":${data.size},"sha256":"${BandInstall.sha256(data)}","kind":"$kind"}"""

    @Test fun customImportKeepsLabelsAndValidatesBytes() {
        val dir = java.nio.file.Files.createTempDirectory("custom-app-test").toFile()
        try {
            val data = f3xFile("External")
            val base = BandApps.Index(listOf(BandApps.Entry("a.f3x", "Built in", 1, "", BandApps.Kind.APP)))
            val entry = CustomBandApps.publish(dir, base, data, "My app", "2.1")
            assertEquals("External", entry.name); assertEquals("My app", entry.displayName)
            val loaded = CustomBandApps.load(dir, base).single()
            assertEquals("2.1", loaded.entry.version); assertArrayEquals(data, loaded.bytes)
            assertThrows(IllegalArgumentException::class.java) { CustomBandApps.publish(dir, base, data, "", "1") }
            assertThrows(IllegalArgumentException::class.java) { CustomBandApps.publish(dir, base, f3xFile("Built in"), "X", "1") }
            dir.listFiles()!!.single().writeText("corrupt")
            assertTrue(CustomBandApps.load(dir, base).isEmpty())
        } finally { dir.deleteRecursively() }
    }

    @Test fun slotChoice() {
        val t = MutableList<BandInstall.Slot?>(16) { slotOf("A$it") }
        assertEquals(5, BandInstall.chooseSlot(t, "A5"))                       // same name: update
        t[3] = null; t[2] = slotOf(null)                                       // a tombstone or empty file is free
        assertEquals(2, BandInstall.chooseSlot(t, "New"))                      // first free
        assertEquals(5, BandInstall.chooseSlot(t, "A5"))                       // same name wins over a free slot
        val full = List<BandInstall.Slot?>(16) { slotOf("A$it") }
        assertNull(BandInstall.chooseSlot(full, "New"))                        // none free
    }

    @Test fun orderingAndHubOrderFile() {
        val d = f3xFile("A")
        val i = BandApps.parseIndex("""{"apps":[${entryOf("A", d, file = "a.f3x")},${entryOf("B", d, file = "b.f3x")},${entryOf("T", d, "test", "t.f3x")},${entryOf("C", d, file = "c.f3x")}]}""")
        assertEquals(listOf("A", "B", "T", "C"), BandApps.ordered(i.entries, emptyList()).map { it.name })
        assertEquals(listOf("C", "A", "B", "T"), BandApps.ordered(i.entries, listOf("C", "gone", "A")).map { it.name })
        assertEquals(listOf("C", "A", "B"), BandApps.move(listOf("A", "B", "C"), "C", "A"))
        assertEquals(listOf("B", "C", "A"), BandApps.move(listOf("A", "B", "C"), "A", "C"))
        val table = MutableList<BandInstall.Slot?>(16) { null }
        table[0] = slotOf("A"); table[3] = slotOf("T"); table[5] = slotOf("C"); table[9] = slotOf("Other")
        // apps in order (C, A), then tests (T), then installed apps the catalog does not know
        assertEquals(listOf(5, 0, 3, 9), BandApps.hubSlots(i, listOf("C", "A"), table))
        val f = BandInstall.encodeHubOrder(listOf(5, 0))
        assertEquals(32, f.size)
        assertEquals("ORD1", String(f, 0, 4, Charsets.US_ASCII))
        assertEquals(listOf(0x25, 0x20), listOf(f[4].toInt() and 0xFF, f[5].toInt() and 0xFF))
        assertTrue((6 until 32).all { f[it] == 0xFF.toByte() })
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.encodeHubOrder(listOf(1, 1)) }
    }

    @Test fun readsTheBandOrderAndRegroups() {
        val table = MutableList<BandInstall.Slot?>(16) { null }
        table[0] = slotOf("A"); table[2] = slotOf("B"); table[4] = slotOf("C")
        val file = BandInstall.encodeHubOrder(listOf(4, 0, 7))               // slot 7 is empty: skipped
        assertEquals(listOf(4, 0, 7), BandInstall.decodeHubOrder(file))
        assertEquals(listOf("C", "A", "B"), BandApps.orderFromBand(table, BandInstall.decodeHubOrder(file)))   // B is not listed: follows
        assertEquals(listOf("A", "B", "C"), BandApps.orderFromBand(table, null))                              // no file: slot order
        assertNull(BandInstall.decodeHubOrder(ByteArray(32)))
        assertNull(BandInstall.decodeHubOrder(null))
        // a group's new sequence goes into the places the group held
        assertEquals(listOf("C", "x", "A", "y", "B"), BandApps.reorderGroup(listOf("A", "x", "B", "y", "C"), listOf("A", "B", "C"), listOf("C", "A", "B")))
    }

    @Test fun discoveredAppsAppearAndKeepTheirBandOrder() {
        val d = f3xFile("A")
        val index = BandApps.parseIndex("""{"apps":[${entryOf("A", d)}]}""")
        val table = MutableList<BandInstall.Slot?>(16) { null }
        table[0] = slotOf("A"); table[4] = slotOf("External", 123, "other")
        val visible = BandApps.visibleEntries(index, table)
        assertEquals(listOf("A", "External"), visible.map { it.name })
        val external = visible.last()
        assertEquals(4, external.discoveredSlot)
        assertFalse(external.bundled)
        assertEquals(BandApps.Status(BandApps.State.CURRENT, 4), BandApps.status(external, table))
        assertEquals(listOf(4, 0), BandApps.hubSlots(index, listOf("External", "A"), table))
        assertEquals(listOf(4), ShortcutsModel.options(table.map { it?.name }, ShortcutsModel.EMPTY, 0).filter { it == 4 })
        assertTrue(TilesModel.options(table.map { it?.name }).contains(4))
        table[4] = null
        assertEquals(BandApps.State.NOT_INSTALLED, BandApps.status(external, table).state)
        assertEquals(listOf("A"), BandApps.visibleEntries(index, table).map { it.name })
    }

    @Test fun duplicateNamesKeepEveryInstalledSlotVisible() {
        val d = f3xFile("A")
        val index = BandApps.parseIndex("""{"apps":[${entryOf("A", d)}]}""")
        val table = MutableList<BandInstall.Slot?>(16) { null }
        table[0] = slotOf("A"); table[1] = slotOf("A")
        table[4] = slotOf("External"); table[5] = slotOf("External")
        val visible = BandApps.ordered(BandApps.visibleEntries(index, table), listOf("External", "A", "External", "A"))
        assertEquals(listOf("External", "A", "External", "A"), visible.map { it.name })
        assertEquals(listOf(4, 0, 5, 1), visible.map { BandApps.status(it, table).slot })
        assertEquals(listOf(4, 0, 5, 1), BandApps.hubSlots(index, listOf("External", "A", "External", "A"), table))
    }

    @Test fun liveReorderMath() {
        assertEquals(listOf(0, 2, 3, 1, 4), ReorderMath.move(listOf(0, 1, 2, 3, 4), 1, 3))
        assertEquals(listOf(2, 0, 1), ReorderMath.move(listOf(0, 1, 2), 2, 0))
        assertEquals(listOf(0, 1), ReorderMath.move(listOf(0, 1), 0, 5))
        val slots = listOf(0 to 0, 20 to 0, 0 to 20)
        assertEquals(20 to -20, ReorderMath.offset(slots, 2, 1))
    }

    @Test fun linkDestinations() {
        assertEquals(LinkDestination.BAND_APPS, LinkDestination.of("Band apps"))
        assertEquals(LinkDestination.SETTINGS_ADVANCED, LinkDestination.of("Band install/read (install)"))
        assertEquals(LinkDestination.MAP, LinkDestination.of("GPS position feed"))
        assertEquals(LinkDestination.TODO, LinkDestination.of("To-do sync"))
    }

    @Test fun parsesIndex() {
        val d = f3xFile("Counter")
        val i = BandApps.parseIndex("""{"apps":[${entryOf("Counter", d)},${entryOf("Probe", d, "test", "p.f3x")}]}""")
        assertNull(i.problem); assertEquals(2, i.entries.size)
        assertEquals(listOf("Counter"), BandApps.apps(i).map { it.name }); assertEquals(listOf("Probe"), BandApps.tests(i).map { it.name })
        assertEquals(BandInstall.sha256(d), i.entries[0].sha256)
    }

    @Test fun bundledFlagDefaultsToTrueAndReadsFalse() {
        val d = f3xFile("A")
        val plain = entryOf("A", d)
        val off = entryOf("T", d, "test", "t.f3x").replace("}", ""","bundled":false}""")
        val i = BandApps.parseIndex("""{"apps":[$plain,$off]}""")
        assertEquals(listOf(true, false), i.entries.map { it.bundled })
        assertNull(i.problem)
    }

    @Test fun missingOrMalformedIndexIsEmptyWithAProblem() {
        assertEquals(BandApps.Index(emptyList(), BandApps.Problem.MISSING), BandApps.parseIndex(null))
        val d = f3xFile("A")
        for (bad in listOf("", "not json", "{}", """{"apps":[]}""", """{"apps":[{"file":"a.f3x"}]}""",
            """{"apps":[${entryOf("A", d, "other")}]}""", """{"apps":[${entryOf("A", d, file = "../a.f3x")}]}""", """{"apps":[${entryOf("A", d, file = "a.bin")}]}""",
            """{"apps":[{"file":"a.f3x","name":"A","size":5,"sha256":"zz","kind":"app"}]}""",
            """{"apps":[${entryOf("A", d)},${entryOf("A", d, file = "b.f3x")}]}""", """{"apps":[${entryOf("A", d)},${entryOf("B", d)}]}""")) {
            val i = BandApps.parseIndex(bad)
            assertTrue(bad, i.entries.isEmpty()); assertEquals(bad, BandApps.Problem.MALFORMED, i.problem)
        }
    }

    @Test fun statusFromTable() {
        val d = f3xFile("Counter"); val e = BandApps.parseIndex("""{"apps":[${entryOf("Counter", d)}]}""").entries[0]
        assertEquals(BandApps.Status(BandApps.State.NOT_READ), BandApps.status(e, null))
        val t = MutableList<BandInstall.Slot?>(16) { null }
        assertEquals(BandApps.Status(BandApps.State.NOT_INSTALLED), BandApps.status(e, t))
        t[4] = slotOf("Counter", sha = "other")
        assertEquals(BandApps.Status(BandApps.State.DIFFERENT, 4), BandApps.status(e, t))
        t[4] = slotOf("Counter", d.size, BandInstall.sha256(d))
        assertEquals(BandApps.Status(BandApps.State.CURRENT, 4), BandApps.status(e, t))
    }

    @Test fun theSameBuildWithoutItsVersionStampIsCurrent() {
        val d = f3xFile("Counter")
        val e = BandApps.Entry("a.f3x", "Counter", d.size, BandInstall.sha256(d), BandApps.Kind.APP, version = "1.5")
        val history = mapOf("unstamped" to "1.5", BandInstall.sha256(d) to "1.5", "older" to "1.4")
        val t = MutableList<BandInstall.Slot?>(16) { null }
        t[4] = slotOf("Counter", d.size, "unstamped")
        assertEquals(BandApps.Status(BandApps.State.CURRENT, 4), BandApps.status(e, t, history))
        assertEquals(BandApps.State.DIFFERENT, BandApps.status(e, t).state)
        t[4] = slotOf("Counter", d.size, "older")
        assertEquals(BandApps.State.DIFFERENT, BandApps.status(e, t, history).state)
        t[4] = slotOf("Counter", d.size, "unknown")
        assertEquals(BandApps.State.DIFFERENT, BandApps.status(e, t, history).state)
        // An imported app's version is typed by the user: only its bytes make it current.
        val custom = e.copy(customLabel = "Mine")
        t[4] = slotOf("Counter", d.size, "unstamped")
        assertEquals(BandApps.State.DIFFERENT, BandApps.status(custom, t, history).state)
    }

    @Test fun verifiedChecksIndexAndFormat() {
        val d = f3xFile("Counter"); val e = BandApps.Entry("a.f3x", "Counter", d.size, BandInstall.sha256(d), BandApps.Kind.APP)
        assertSame(d, BandApps.verified(e, d))
        assertThrows(BandInstall.InstallException::class.java) { BandApps.verified(e, d.copyOf().also { it[100] = (it[100] + 1).toByte() }) }
        assertThrows(BandInstall.InstallException::class.java) { BandApps.verified(e.copy(name = "Dice"), d) }
        val junk = ByteArray(200)
        assertThrows(BandInstall.InstallException::class.java) { BandApps.verified(e.copy(size = 200, sha256 = BandInstall.sha256(junk)), junk) }
    }

    @Test fun installUpdatesSameNameThenFirstFreeAndRelists() {
        val old = f3xFile("Counter", seed = 3)
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Other"), "/user/hub/a01.f3x" to old))
        val fresh = f3xFile("Counter", seed = 5)
        val r = BandApps.installAndList(client(b), fresh, null, false, noPause)
        assertEquals(1, r.installed!!.slot); assertEquals("Counter", r.installed!!.replaced)
        assertArrayEquals(fresh, b.files["/user/hub/a01.f3x"])
        assertEquals(BandInstall.sha256(fresh), r.table[1]!!.sha256)
        val dice = f3xFile("Dice")
        val r2 = BandApps.installAndList(client(b), dice, null, false, noPause)
        assertEquals(2, r2.installed!!.slot); assertNull(r2.installed!!.replaced); assertEquals("Dice", r2.table[2]!!.name)
    }

    @Test fun fullBandReportsTheTableThenForcedReplace() {
        val b = MockBand((0 until 16).associate { "/user/hub/a%02d.f3x".format(it) to f3xFile("A$it") }.toMutableMap())
        val x = assertThrows(BandInstall.NoFreeSlotException::class.java) { BandApps.installAndList(client(b), f3xFile("New"), null, false, noPause) }
        assertEquals("A7", x.table[7]!!.name)
        val r = BandApps.installAndList(client(b), f3xFile("New"), 7, true, noPause)
        assertEquals("A7", r.installed!!.replaced); assertEquals("New", r.table[7]!!.name)
        assertThrows(BandInstall.InstallException::class.java) { BandApps.installAndList(client(b), f3xFile("New2"), 8, false, noPause) }   // other app, no force
    }

    @Test fun removeClearsSlotAndRelists() {
        val b = MockBand(mutableMapOf("/user/hub/a02.f3x" to f3xFile("Dice")))
        val r = BandApps.removeAndList(client(b), 2, noPause)
        assertNull(r.installed); assertNull(r.table[2]!!.name)
        assertArrayEquals(BandInstall.TOMBSTONE, b.files["/user/hub/a02.f3x"])
    }

    /** The real bundle, when scripts/bundle-f3x has run: the index matches the files and every file passes the companion's checks. */
    @Test fun realBundleIsConsistent() {
        val dir = java.io.File("build-f3x/assets/f3x")
        org.junit.Assume.assumeTrue("no bundle", java.io.File(dir, "index.json").isFile)
        val i = BandApps.parseIndex(java.io.File(dir, "index.json").readText())
        assertNull(i.problem); assertTrue(i.entries.size >= 10)
        assertTrue(i.entries.any { !it.bundled }); assertTrue(i.entries.filter { !it.bundled }.all { it.kind == BandApps.Kind.TEST })
        i.entries.filter { it.bundled }.forEach { BandApps.verified(it, java.io.File(dir, it.file).readBytes()) }
        i.entries.filter { !it.bundled }.forEach { assertFalse(java.io.File(dir, it.file).exists()) }
    }

    @Test fun versionsAndHistoryComeFromTheIndex() {
        val d = f3xFile("Counter"); val old = f3xFile("Counter", seed = 9)
        val text = """{"apps":[{"file":"c.f3x","name":"Counter","size":${d.size},"sha256":"${BandInstall.sha256(d)}","kind":"app","version":"1.2"}],
            "history":{"Counter":{"${BandInstall.sha256(old)}":"1.1","${BandInstall.sha256(d)}":"1.2","nothex":"9.9"}}}"""
        val i = BandApps.parseIndex(text)
        assertEquals("1.2", i.entries[0].version)
        assertEquals("1.1", i.versionOf("Counter", BandInstall.sha256(old))); assertEquals("1.2", i.versionOf("Counter", BandInstall.sha256(d)))
        assertNull(i.versionOf("Counter", "0".repeat(64))); assertNull(i.versionOf("Counter", null as String?)); assertNull(i.versionOf("Dice", BandInstall.sha256(d)))
        // a slot: the history of its bytes wins over its header stamp, which covers bytes the companion does not know
        assertEquals("1.1", i.versionOf("Counter", BandInstall.Slot("Counter", old.size, BandInstall.sha256(old), "7.0")))
        assertEquals("7.0", i.versionOf("Counter", BandInstall.Slot("Counter", 10, "0".repeat(64), "7.0")))
        assertNull(i.versionOf("Counter", BandInstall.Slot("Counter", 10, "0".repeat(64))))
        assertNull(i.versionOf("Counter", null as BandInstall.Slot?))
        // an index of an older bundle (no versions, no history) still parses
        val plain = BandApps.parseIndex("""{"apps":[${entryOf("Counter", d)}]}""")
        assertEquals("", plain.entries[0].version); assertTrue(plain.history.isEmpty()); assertNull(plain.versionOf("Counter", BandInstall.sha256(d)))
    }

    private fun slotReads(b: MockBand) = b.log.filter { it.startsWith("061/user/hub/a") }.map { it.substring(3).trimEnd('\u0000') }
    private fun tableOf(b: MockBand) = BandInstall.list(client(b), noPause)

    @Test fun hintedUpdateReadsOnlyItsOwnSlotAndKeepsTheRestOfTheCachedTable() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Other"), "/user/hub/a01.f3x" to f3xFile("Counter", seed = 3)))
        val cached = tableOf(b); b.log.clear()
        val fresh = f3xFile("Counter", seed = 5)
        val r = BandApps.installAndList(client(b), fresh, null, false, noPause, hint = cached, reread = false)
        assertEquals(1, r.installed!!.slot); assertEquals("Counter", r.installed!!.replaced)
        assertArrayEquals(fresh, b.files["/user/hub/a01.f3x"])
        assertEquals(setOf("/user/hub/a01.f3x"), slotReads(b).toSet())            // the probe and the read-back, nothing else
        assertEquals(2, slotReads(b).size)
        assertFalse(r.fresh)                                                       // the other 15 entries are the caller's earlier reading
        assertEquals(BandInstall.Slot("Counter", fresh.size, BandInstall.sha256(fresh)), r.table[1])
        assertEquals(cached[0], r.table[0]); (2 until 16).forEach { assertEquals(cached[it], r.table[it]) }
    }

    @Test fun aStaleHintFallsBackToAFullScanWhoseTableIsFresh() {
        // the cache says Counter is in slot 1, the band now has another app there (and Counter nowhere)
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Other"), "/user/hub/a01.f3x" to f3xFile("Else")))
        val cached = MutableList<BandInstall.Slot?>(16) { null }
        cached[0] = slotOf("Other"); cached[1] = slotOf("Counter")
        val fresh = f3xFile("Counter")
        val r = BandApps.installAndList(client(b), fresh, null, false, noPause, hint = cached, reread = false)
        assertEquals(2, r.installed!!.slot); assertNull(r.installed!!.replaced)
        assertTrue(r.installed!!.scanned); assertTrue(r.fresh)
        assertEquals("Else", r.table[1]!!.name)                                    // the scan's reading, not the stale hint
        assertArrayEquals(fresh, b.files["/user/hub/a02.f3x"])
        assertEquals(1 + 16 + 1, slotReads(b).size)                               // the failed probe, the scan, the read-back; no re-read
    }

    @Test fun aHintedSlotThatReadsMissingFallsBackToAFullScan() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Other")))
        val cached = MutableList<BandInstall.Slot?>(16) { null }; cached[0] = slotOf("Other"); cached[1] = slotOf("Counter")
        val r = BandApps.installAndList(client(b), f3xFile("Counter"), null, false, noPause, hint = cached, reread = false)
        assertEquals(1, r.installed!!.slot); assertTrue(r.fresh); assertTrue(r.installed!!.scanned)
        assertEquals(1 + 16 + 1, slotReads(b).size)
    }

    @Test fun withoutAHintAScanChoosesTheSlotAndNoSecondScanFollowsWhenRereadIsOff() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Other")))
        val r = BandApps.installAndList(client(b), f3xFile("Counter"), null, false, noPause, reread = false)
        assertEquals(1, r.installed!!.slot); assertTrue(r.fresh)
        assertEquals("Other", r.table[0]!!.name); assertEquals("Counter", r.table[1]!!.name)
        assertEquals(16 + 1, slotReads(b).size)                                    // 16 for the scan, 1 read-back
        val c = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Other")))
        BandApps.installAndList(client(c), f3xFile("Counter"), null, false, noPause)       // default: re-read all 16
        assertEquals(16 + 1 + 16, slotReads(c).size)
    }

    @Test fun anExplicitSlotWithoutAHintStillReadsTheSixteenSlotsAfterwards() {
        val b = MockBand(mutableMapOf("/user/hub/a03.f3x" to f3xFile("Counter", seed = 2)))
        val r = BandApps.installAndList(client(b), f3xFile("Counter", seed = 4), 3, false, noPause, reread = false)
        assertTrue(r.fresh); assertEquals(1 + 1 + 16, slotReads(b).size)
        assertEquals(BandInstall.sha256(f3xFile("Counter", seed = 4)), r.table[3]!!.sha256)
    }

    @Test fun anExplicitSlotWithAHintReadsOnlyThatSlotAndMarksTheTableNotFresh() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Other"), "/user/hub/a03.f3x" to f3xFile("Counter", seed = 2)))
        val cached = tableOf(b); b.log.clear()
        val r = BandApps.installAndList(client(b), f3xFile("Counter", seed = 4), 3, false, noPause, hint = cached, reread = false)
        assertFalse(r.fresh); assertEquals(setOf("/user/hub/a03.f3x"), slotReads(b).toSet()); assertEquals(2, slotReads(b).size)
        assertEquals(cached[0], r.table[0]); assertNotEquals(cached[3], r.table[3])
        // a hint of the wrong length is ignored: the table is read from the band
        b.log.clear()
        val r2 = BandApps.installAndList(client(b), f3xFile("Counter", seed = 6), 3, false, noPause, hint = cached.take(15), reread = false)
        assertTrue(r2.fresh); assertEquals(1 + 1 + 16, slotReads(b).size)
    }

    @Test fun rereadTrueIgnoresTheHintForItsTableAndIsFresh() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Counter", seed = 2)))
        val cached = tableOf(b); b.log.clear()
        val r = BandApps.installAndList(client(b), f3xFile("Counter", seed = 4), null, false, noPause, hint = cached)
        assertTrue(r.fresh); assertEquals(1 + 1 + 16, slotReads(b).size)           // probe, read-back, all sixteen
        assertEquals(BandInstall.sha256(f3xFile("Counter", seed = 4)), r.table[0]!!.sha256)
    }

    @Test fun aFailedWriteThrowsSoNoTableIsReturnedForTheCacheToKeep() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Counter", seed = 2)), refuseWrites = true)
        val cached = tableOf(b)
        assertThrows(BandFiles.BandException::class.java) {
            BandApps.installAndList(client(b), f3xFile("Counter", seed = 4), null, false, noPause, hint = cached, reread = false)
        }
        assertArrayEquals(f3xFile("Counter", seed = 2), b.files["/user/hub/a00.f3x"])
    }

    @Test fun removeWithAHintReplacesOnlyThatSlotAndIsNotFresh() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Other"), "/user/hub/a02.f3x" to f3xFile("Dice")))
        val cached = tableOf(b); b.log.clear()
        val r = BandApps.removeAndList(client(b), 2, noPause, cached)
        assertNull(r.installed); assertFalse(r.fresh)
        assertEquals(BandInstall.Slot(null, 8, BandInstall.sha256(BandInstall.TOMBSTONE)), r.table[2])
        (0 until 16).filter { it != 2 }.forEach { assertEquals(cached[it], r.table[it]) }
        assertArrayEquals(BandInstall.TOMBSTONE, b.files["/user/hub/a02.f3x"])
        assertEquals(setOf("/user/hub/a02.f3x"), slotReads(b).toSet())
        // the cached list itself is not changed
        assertEquals("Dice", cached[2]!!.name)
    }

    @Test fun removeWithoutAUsableHintReadsAllSixteenSlots() {
        val b = MockBand(mutableMapOf("/user/hub/a02.f3x" to f3xFile("Dice")))
        val r = BandApps.removeAndList(client(b), 2, noPause)
        assertTrue(r.fresh); assertEquals(2 + 16, slotReads(b).size)      // the slot's own read and read-back, then all sixteen
        b.files["/user/hub/a02.f3x"] = f3xFile("Dice"); b.log.clear()
        val r2 = BandApps.removeAndList(client(b), 2, noPause, List(15) { null })
        assertTrue(r2.fresh); assertEquals(2 + 16, slotReads(b).size)
    }

    @Test fun legacyLinkBuildsAreFlaggedByVersion() {
        assertEquals(1, BandApps.compareVersions("1.10", "1.9")); assertEquals(0, BandApps.compareVersions("1.4", "1.4.0")); assertNull(BandApps.compareVersions("1.x", "1.0"))
        assertTrue(BandApps.needsLinkUpdate("Map", "1.47")); assertTrue(BandApps.needsLinkUpdate("Map", "1.9"))
        assertFalse(BandApps.needsLinkUpdate("Map", "1.48")); assertTrue(BandApps.needsLinkUpdate("WhatsApp viewer", "1.14"))
        assertFalse(BandApps.needsLinkUpdate("WhatsApp viewer", "1.15")); assertTrue(BandApps.needsLinkUpdate("Home controls", "1.0"))
        assertFalse(BandApps.needsLinkUpdate("Home controls", "1.7")); assertFalse(BandApps.needsLinkUpdate("Home controls", null))
        assertFalse(BandApps.needsLinkUpdate("Music", "1.0"))
    }

    @Test fun anImportedAppsVersionComesFromItsHeaderElseItsFileNameElseIsTyped() {
        for ((name, v) in listOf("Dice-v1.5.f3x" to "1.5", "dice-V2.f3x" to "2", "My-App-v1.5.3.f3x" to "1.5.3", "Dice-v1.5-beta.f3x" to "1.5-beta",
                "Dice-v1.5 (1).f3x" to "1.5", "Dice-v1.5(2).F3X" to "1.5"))
            assertEquals(name, v, CustomBandApps.versionFromFileName(name))
        for (name in listOf("Dice.f3x", "Dice-1.5.f3x", "Dice-v1.5.f3x.zip", "Dice-v.f3x", "Dice-v1.5-longsuffix.f3x", "1234", null))
            assertNull(name, CustomBandApps.versionFromFileName(name))
        val unstamped = F3x.parse(f3xFile("Dice")); val stamped = F3x.parse(f3xFile("Dice", version = "1.7"))
        assertEquals("1.7", CustomBandApps.suggestedVersion(stamped, "Dice-v1.5.f3x"))
        assertEquals("1.5", CustomBandApps.suggestedVersion(unstamped, "Dice-v1.5.f3x"))
        assertEquals("", CustomBandApps.suggestedVersion(unstamped, "Dice.f3x"))
    }
}
