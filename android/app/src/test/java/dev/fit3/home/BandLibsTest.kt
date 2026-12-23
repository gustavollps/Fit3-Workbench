package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BandLibsTest {
    private fun sha(b: ByteArray) = BandInstall.sha256(b)
    private fun bad(block: () -> Unit) = assertThrows(IllegalArgumentException::class.java) { block() }

    @Test fun catalogIsFixedAndSafe() {
        assertEquals(listOf("opuscodec", "kbddict", "kbddict_en"), BandLibs.CATALOG.map { it.id })
        assertEquals(BandLibs.CATALOG.size, BandLibs.CATALOG.map { it.path }.toSet().size)
        assertEquals(BandLibs.CATALOG.size, BandLibs.CATALOG.map { it.id }.toSet().size)
        for (l in BandLibs.CATALOG) {
            // A /user root file, or a file directly in one app data folder (/user/appdata/<app>/, watch/appdata.h).
            val inAppData = BandFiles.appDataFolder(l.path) != null && l.path.count { it == '/' } == 4
            assertTrue(l.path, l.path.startsWith("/user/") && !l.path.startsWith("/user/hub/") && (l.path.count { it == '/' } == 2 || inAppData) && ".." !in l.path)
            assertTrue(l.maxBytes > 0)
            assertTrue(l.id.matches(Regex("[a-z0-9_]{1,20}")))
        }
        assertEquals("/user/appdata/music/opuscodec.f3x", BandLibs.find("opuscodec")!!.path)
        assertEquals("/user/appdata/kbd/ptbr.dic", BandLibs.find("kbddict")!!.path)
        // Must equal watch/kbd_dict.h KD_MAX_BYTES (the Keyboard app rejects a larger file) and scripts/band-install PUSH_TARGETS.
        assertEquals(1536 * 1024, BandLibs.find("kbddict")!!.maxBytes)
        assertEquals("/user/appdata/kbd/en.dic", BandLibs.find("kbddict_en")!!.path)
        assertEquals(1536 * 1024, BandLibs.find("kbddict_en")!!.maxBytes)
        assertTrue(BandStorage.FILES.map { it.path }.containsAll(BandLibs.CATALOG.map { it.path } + "/user/opusbench.txt"))
    }

    @Test fun requestRejectsUnknownNamesPathsAndOversize() {
        val d = ByteArray(100) { it.toByte() }
        assertEquals("opuscodec", BandRequest.of("t", "PUSH", d, sha(d), null, false, null, "opuscodec").lib)
        bad { BandRequest.of("t", "PUSH", d, sha(d), null, false, null, "tiles") }
        bad { BandRequest.of("t", "PUSH", d, sha(d), null, false, null, null) }
        bad { BandRequest.of("t", "PUSH", d, sha(d), null, false, null, "/user/hub/a00.f3x") }
        bad { BandRequest.of("t", "PUSH", d, sha(d), null, false, null, "opuscodec/../x") }
        bad { BandRequest.of("t", "PUSH", d, sha(d), null, false, "/user/tiles.cfg", "opuscodec") }   // no path from input
        bad { BandRequest.of("t", "PUSH", d, sha(d), 3, false, null, "opuscodec") }
        bad { BandRequest.of("t", "PUSH", d, sha(d), null, true, null, "opuscodec") }
        bad { BandRequest.of("t", "PUSH", d, "00", null, false, null, "opuscodec") }
        bad { BandRequest.of("t", "PUSH", null, null, null, false, null, "opuscodec") }
        bad { BandRequest.of("t", "PUSH", ByteArray(0), sha(ByteArray(0)), null, false, null, "opuscodec") }
        val big = ByteArray(256 * 1024 + 1)
        bad { BandRequest.of("t", "PUSH", big, sha(big), null, false, null, "opuscodec") }
        val max = ByteArray(256 * 1024)
        BandRequest.of("t", "PUSH", max, sha(max), null, false, null, "opuscodec")
    }

    @Test fun pushWritesOnlyTheCatalogPathAndVerifies() {
        val b = MockBand()
        val d = ByteArray(5000) { (it * 7).toByte() }
        val records = ArrayList<BandLibs.Record>(); val progress = ArrayList<Int>()
        val text = BandRequest.of("t", "PUSH", d, sha(d), null, false, null, "opuscodec").perform(BandFiles(b.input, b.output) { }, progress = { progress += it }, pushed = { records += it })
        assertTrue(text, text.contains(sha(d)))
        assertArrayEquals(d, b.files["/user/appdata/music/opuscodec.f3x"]); assertEquals(setOf("/user/appdata/music/opuscodec.f3x"), b.files.keys)
        assertEquals(1, records.size); assertEquals(sha(d), records[0].sha256); assertEquals(5000, records[0].size)
        assertEquals(100, progress.last()); assertTrue(progress.zipWithNext().all { (x, y) -> x <= y })
    }

    @Test fun pushFailsWithoutRecordWhenReadBackDiffers() {
        val b = MockBand(readReplyOverride = "AT^FI=ERR")
        val d = ByteArray(300) { 9 }
        val records = ArrayList<BandLibs.Record>()
        assertThrows(Exception::class.java) { BandLibs.push(BandFiles(b.input, b.output) { }, "opuscodec", d, onVerified = { records += it }) }
        assertTrue(records.isEmpty())
    }

    @Test fun dictionariesAreTheLanguageRows() {
        assertEquals(listOf("kbddict", "kbddict_en"), BandLibs.DICTIONARIES.map { it.id })
        assertEquals(listOf("/user/appdata/kbd/ptbr.dic", "/user/appdata/kbd/en.dic"), BandLibs.DICTIONARIES.map { it.path })
        assertTrue(BandLibs.DICTIONARIES.all { !it.lang.isNullOrBlank() })
        assertTrue(BandLibs.pickedByDefault(BandLibs.BundleState.MISSING))
        assertTrue(BandLibs.pickedByDefault(BandLibs.BundleState.UPDATE))
        assertFalse(BandLibs.pickedByDefault(BandLibs.BundleState.INSTALLED))
    }

    @Test fun pushEachWritesInOrderAndKeepsEarlierRecordsOnFailure() {
        val b = MockBand()
        val pt = ByteArray(700) { 1 }; val en = ByteArray(900) { 2 }
        val records = ArrayList<BandLibs.Record>(); val seen = ArrayList<Pair<Int, Int>>()
        val texts = BandLibs.pushEach(BandFiles(b.input, b.output) { }, listOf("kbddict" to pt, "kbddict_en" to en), { i, p -> seen += i to p }, { records += it })
        assertEquals(2, texts.size)
        assertArrayEquals(pt, b.files["/user/appdata/kbd/ptbr.dic"]); assertArrayEquals(en, b.files["/user/appdata/kbd/en.dic"])
        assertEquals(listOf("kbddict", "kbddict_en"), records.map { it.id })
        assertEquals(0, seen.first().first); assertEquals(1, seen.last().first); assertTrue(seen.map { it.first }.zipWithNext().all { (x, y) -> x <= y })
        records.clear()
        assertThrows(Exception::class.java) { BandLibs.pushEach(BandFiles(b.input, b.output) { }, listOf("kbddict" to pt, "nope" to en), onVerified = { records += it }) }
        assertEquals(listOf("kbddict"), records.map { it.id })
    }

    /** A band whose Keyboard never ran: nothing is sent or recorded, and the error stays the one [BandStorageManager.withAppFolder] reacts to. */
    @Test fun pushIntoAMissingAppFolderKeepsItsError() {
        val b = MockBand().apply { missingDirs += "/user/appdata/kbd" }
        val records = ArrayList<BandLibs.Record>()
        val push = { BandLibs.pushEach(BandFiles(b.input, b.output) { }, listOf("kbddict" to ByteArray(300) { 7 }), onVerified = { records += it }) }
        val e = assertThrows(BandFiles.AppDataFolderMissing::class.java) { push() }
        assertEquals("/user/appdata/kbd", e.folder)
        assertTrue(records.isEmpty()); assertTrue(b.files.isEmpty())
        b.missingDirs.clear()
        push()
        assertEquals(listOf("kbddict"), records.map { it.id })
    }

    @Test fun storeKeepsOneRecordPerKnownLib() {
        var saved: String? = null
        val s = BandLibs.Store({ saved }, { saved = it })
        assertTrue(s.all().isEmpty())
        s.put(BandLibs.Record("opuscodec", "a".repeat(64), 10, 1)); s.put(BandLibs.Record("kbddict", "b".repeat(64), 20, 2)); s.put(BandLibs.Record("opuscodec", "c".repeat(64), 11, 3))
        s.put(BandLibs.Record("unknown", "d".repeat(64), 1, 4))
        assertEquals(setOf("opuscodec", "kbddict"), s.all().keys)
        assertEquals(11, s.all()["opuscodec"]!!.size)
    }

    @Test fun bundledIndexAndStateCheck() {
        val sha = "a".repeat(64)
        val parsed = BandLibs.parseBundledIndex("""{"libs":[{"id":"opuscodec","file":"opuscodec.f3lb","size":1234,"sha256":"$sha"}]}""")
        val entry = parsed["opuscodec"]!!
        assertEquals("opuscodec.f3lb", entry.file)
        assertEquals(1234, entry.size)
        assertEquals(BandLibs.BundleState.MISSING, BandLibs.bundleState(null, entry))
        assertEquals(BandLibs.BundleState.INSTALLED, BandLibs.bundleState(BandLibs.Record("opuscodec", sha, 1234, 1L), entry))
        assertEquals(BandLibs.BundleState.UPDATE, BandLibs.bundleState(BandLibs.Record("opuscodec", "b".repeat(64), 1234, 1L), entry))
        assertTrue(BandLibs.parseBundledIndex("""{"libs":[{"id":"opuscodec","file":"../bad.f3lb","size":10,"sha256":"$sha"}]}""").isEmpty())
    }

    @Test fun bundledOpusCodecAssetMatchesIndex() {
        val dir = java.io.File("build-f3x/assets/libs")
        val index = BandLibs.parseBundledIndex(java.io.File(dir, "index.json").readText())
        val entry = index["opuscodec"]!!
        val bytes = java.io.File(dir, entry.file).readBytes()
        assertEquals(entry.size, bytes.size)
        assertEquals(entry.sha256, BandInstall.sha256(bytes))
        assertEquals("F3LB", String(bytes, 0, 4, Charsets.US_ASCII))
        BandLibs.check("opuscodec", bytes)
    }

    @Test fun bundledKeyboardDictionaryMatchesIndex() {
        val dir = java.io.File("build-f3x/assets/libs")
        val index = BandLibs.parseBundledIndex(java.io.File(dir, "index.json").readText())
        assertEquals(setOf("opuscodec", "kbddict", "kbddict_en"), index.keys)
        for ((id, file) in listOf("kbddict" to "kbd_ptbr.dic", "kbddict_en" to "kbd_en.dic")) {
            val entry = index[id]!!
            assertEquals(file, entry.file)
            val bytes = java.io.File(dir, entry.file).readBytes()
            assertEquals(entry.size, bytes.size)
            assertEquals(entry.sha256, BandInstall.sha256(bytes))
            assertEquals("KDIC", String(bytes, 0, 4, Charsets.US_ASCII))
            BandLibs.check(id, bytes)
        }
    }
}
