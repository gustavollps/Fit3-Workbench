package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import java.util.zip.CRC32

/** A valid .f3x as src/f3x/f3x.py packs it: header, 2112-byte icon, image, two relocation bytes; [version] stamped as watch/f3x_version.py does. */
fun f3xFile(name: String, imageSize: Int = 64, fw: Long = F3x.FW_ID, seed: Int = 1, version: String? = null): ByteArray {
    val body = ByteArray(2112 + imageSize + 2) { (it * seed).toByte() }
    body[2112 + imageSize] = 1; body[2112 + imageSize + 1] = 1
    val h = java.nio.ByteBuffer.allocate(64).order(java.nio.ByteOrder.LITTLE_ENDIAN)
    h.put("F3X1".toByteArray()).putShort(1).putShort(0).putInt(fw.toInt()).putInt(imageSize).putInt(0).putInt(2)
        .putInt(CRC32().apply { update(body) }.value.toInt()).put(name.toByteArray().copyOf(24)).put(version?.let { "V$it".toByteArray().copyOf(12) } ?: ByteArray(12))
    return h.array() + body
}

fun tilesCfgFile(vararg slots: Int): ByteArray {
    val body = "TIL1".toByteArray() + slots.map { it.toByte() }.toByteArray()
    val c = CRC32().apply { update(body) }.value
    return body + byteArrayOf(c.toByte(), (c shr 8).toByte(), (c shr 16).toByte(), (c shr 24).toByte())
}

class BandInstallTest {
    private fun client(b: MockBand) = BandFiles(b.input, b.output) { }
    private val noPause: (Long) -> Unit = { }

    @Test fun firmwareIdMatchesToolkit() = assertEquals(0xdf60a3ccL, F3x.FW_ID)   // python3: zlib.crc32(b"R390XXU0AZA3")

    /** The real build output, when present (build/ is not in git): the parser must accept what the toolkit packs. */
    @Test fun parsesRealBuiltApps() {
        val dir = java.io.File("../../build/watch")
        val apps = dir.listFiles { f -> f.name.endsWith(".f3x") }.orEmpty()
        org.junit.Assume.assumeTrue("no build/watch/*.f3x", apps.isNotEmpty())
        apps.forEach { assertTrue(it.name, F3x.parse(it.readBytes()).name.isNotEmpty()) }
    }

    @Test fun parsesAValidApp() = assertEquals("Home", F3x.parse(f3xFile("Home")).name)

    @Test fun readsTheVersionStampedInTheHeader() {
        assertEquals("1.5", F3x.parse(f3xFile("Home", version = "1.5")).version)
        assertEquals("2.0-beta_1", F3x.version(f3xFile("Home", version = "2.0-beta_1")))
        assertNull(F3x.parse(f3xFile("Home")).version)   // every older build: reserved bytes all zero
        fun field(vararg b: Int) = f3xFile("Home").also { d -> b.forEachIndexed { i, v -> d[52 + i] = v.toByte() } }
        assertNull(F3x.version(field('X'.code, '1'.code)))                 // no marker
        assertNull(F3x.version(field('V'.code)))                           // empty
        assertNull(F3x.version(field('V'.code, '1'.code, 0, '2'.code)))    // bytes after the padding
        assertNull(F3x.version(field('V'.code, ' '.code)))                 // a character outside the set
        assertNull(F3x.version(field('V'.code, *IntArray(11) { '1'.code })))  // 11 characters: no room for the NUL
        assertNull(F3x.version(ByteArray(40)))
    }

    @Test fun aSlotCarriesTheStampedVersion() {
        val b = MockBand(); val data = f3xFile("Dice", version = "1.4")
        b.files[BandInstall.slotPath(2)] = data
        assertEquals(BandInstall.Slot("Dice", data.size, BandInstall.sha256(data), "1.4"), BandInstall.readSlot(client(b), 2))
    }

    @Test fun imageLimitAllowsExpandedAppsAndRejectsLargerOnes() {
        val max = f3xFile("Large", imageSize = 0x20000)
        assertEquals(0x20000, F3x.parse(max).imageSize)
        val worst = max.copyOf(max.size + 0x2000 - 2)
        java.nio.ByteBuffer.wrap(worst).order(java.nio.ByteOrder.LITTLE_ENDIAN).putInt(20, 0x2000)
            .putInt(24, CRC32().apply { update(worst, 64, worst.size - 64) }.value.toInt())
        assertEquals(141440, worst.size)
        assertEquals(0x20000, F3x.parse(worst).imageSize)
        assertTrue(worst.size <= 160 * 1024) // largest legal file fits the read-back limit (BandInstall.READ_LIMIT)
        assertThrows(F3x.F3xException::class.java) { F3x.parse(f3xFile("Too large", imageSize = 0x20004)) }
    }

    @Test fun rejectsDamagedApps() {
        val good = f3xFile("Home")
        assertThrows(F3x.F3xException::class.java) { F3x.parse(good.copyOf(good.size - 1)) }
        assertThrows(F3x.F3xException::class.java) { F3x.parse(good.clone().also { it[200] = (it[200] + 1).toByte() }) }
        assertThrows(F3x.F3xException::class.java) { F3x.parse(f3xFile("Home", fw = 1234)) }
        assertThrows(F3x.F3xException::class.java) { F3x.parse(f3xFile("Home", imageSize = 62)) }
        assertThrows(F3x.F3xException::class.java) { F3x.parse(BandInstall.TOMBSTONE) }
    }

    @Test fun installGoesToFirstFreeSlotAndReadsBack() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Home"), "/user/hub/a01.f3x" to BandInstall.TOMBSTONE))
        val app = f3xFile("Todo", seed = 3)
        val r = BandInstall.install(client(b), app, null, false, noPause)
        assertEquals(1, r.slot); assertEquals("Todo", r.name); assertNull(r.replaced)
        assertArrayEquals(app, b.files["/user/hub/a01.f3x"])
    }

    /** 2026-11-30: `install --slot 7` into an empty slot read the slot, then wrote at once; the missing-file reply's tail ("AT^FI...") was taken for the answer to "300". */
    @Test fun installIntoAnEmptySlotRightAfterTheMissingFileRead() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Home")), lateTailAfterPolls = 3)
        val app = f3xFile("Counter", seed = 5)
        val r = BandInstall.install(client(b), app, 8, false, noPause)
        assertEquals(8, r.slot); assertNull(r.replaced)
        assertArrayEquals(app, b.files["/user/hub/a08.f3x"])
    }

    @Test fun aRefusedWriteStartSaysNothingWasWritten() {
        val b = MockBand(refuseWrites = true)
        val e = assertThrows(BandInstall.InstallException::class.java) { BandInstall.install(client(b), f3xFile("Counter", seed = 5), 9, false, noPause) }
        assertTrue(e.message!!, e.message!!.contains("nothing was sent"))
    }

    @Test fun installUpdatesTheSlotOfTheSameName() {
        val b = MockBand(mutableMapOf("/user/hub/a03.f3x" to f3xFile("Todo", seed = 2)))
        val app = f3xFile("Todo", seed = 5)
        val r = BandInstall.install(client(b), app, null, false, noPause)
        assertEquals(3, r.slot); assertEquals("Todo", r.replaced)
        assertArrayEquals(app, b.files["/user/hub/a03.f3x"]); assertNull(b.files["/user/hub/a00.f3x"])
    }

    private fun reads(b: MockBand) = b.log.count { it.startsWith("061") }

    @Test fun aKnownSlotOfTheSameNameIsProbedAloneNotScanned() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Home"), "/user/hub/a03.f3x" to f3xFile("Todo", seed = 2)))
        val hint = BandInstall.list(client(b), noPause); b.log.clear()
        val app = f3xFile("Todo", seed = 5)
        val r = BandInstall.install(client(b), app, null, false, noPause, hint)
        assertEquals(3, r.slot); assertEquals("Todo", r.replaced); assertFalse(r.scanned)
        assertArrayEquals(app, b.files["/user/hub/a03.f3x"])
        assertEquals(2, reads(b))     // the probe of slot 3 and the read-back, not 16 more
        assertEquals(BandInstall.sha256(app), r.table!![3]!!.sha256); assertEquals("Home", r.table!![0]!!.name)
    }

    @Test fun aStaleHintFallsBackToTheFullScan() {
        val b = MockBand(mutableMapOf("/user/hub/a05.f3x" to f3xFile("Todo", seed = 2)))
        val hint = BandInstall.list(client(b), noPause)
        b.files["/user/hub/a05.f3x"] = f3xFile("Dice"); b.files["/user/hub/a09.f3x"] = f3xFile("Todo", seed = 4)   // the band changed since the hint
        val r = BandInstall.install(client(b), f3xFile("Todo", seed = 6), null, false, noPause, hint)
        assertEquals(9, r.slot); assertTrue(r.scanned)
        assertEquals("Dice", F3x.parse(b.files["/user/hub/a05.f3x"]!!).name)
    }

    @Test fun aNewAppWithAHintStillScansForItsSlot() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Home")))
        val hint = BandInstall.list(client(b), noPause)
        val r = BandInstall.install(client(b), f3xFile("Todo", seed = 3), null, false, noPause, hint)
        assertEquals(1, r.slot); assertTrue(r.scanned)
    }

    @Test fun namedSlotOfAnotherAppNeedsForce() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Home")))
        val app = f3xFile("Todo")
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.install(client(b), app, 0, false, noPause) }
        assertEquals("Home", F3x.parse(b.files["/user/hub/a00.f3x"]!!).name)
        assertEquals("Home", BandInstall.install(client(b), app, 0, true, noPause).replaced)
        assertArrayEquals(app, b.files["/user/hub/a00.f3x"])
    }

    @Test fun refusesInvalidAppsAndSlotsBeforeWriting() {
        val b = MockBand()
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.install(client(b), byteArrayOf(1, 2, 3), null, false, noPause) }
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.install(client(b), f3xFile("Home"), 16, false, noPause) }
        assertTrue(b.files.isEmpty())
    }

    @Test fun allSlotsTaken() {
        val b = MockBand((0 until 16).associate { "/user/hub/a%02d.f3x".format(it) to f3xFile("A$it") }.toMutableMap())
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.install(client(b), f3xFile("New"), null, false, noPause) }
    }

    @Test fun removeWritesTombstoneAndListShowsIt() {
        val b = MockBand(mutableMapOf("/user/hub/a02.f3x" to f3xFile("Dice")))
        assertEquals("Dice", BandInstall.remove(client(b), 2)?.name)
        assertArrayEquals(BandInstall.TOMBSTONE, b.files["/user/hub/a02.f3x"])
        val table = BandInstall.list(client(b), noPause)
        assertEquals(16, table.size); assertNull(table[0]); assertEquals(BandInstall.Slot(null, 8, BandInstall.sha256(BandInstall.TOMBSTONE)), table[2])
        assertTrue(BandInstall.describe(table).contains("slot  2  free (not an app)"))
    }

    @Test fun tilesCfgIsValidatedAndWritten() {
        val cfg = tilesCfgFile(0, 6, 6, 0xFF, 0xFF)
        val b = MockBand(mutableMapOf(BandInstall.TILES_CFG to tilesCfgFile(0, 6, 255, 255, 255)))
        assertEquals(listOf(0, 6, 6, 0xFF, 0xFF), BandInstall.writeTilesCfg(client(b), cfg))
        assertArrayEquals(cfg, b.files["/user/tiles.cfg"])
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.decodeTilesCfg(cfg.clone().also { it[12] = 0 }) }
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.decodeTilesCfg(tilesCfgFile(0, 6, 16, 0xFF, 0xFF)) }
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.decodeTilesCfg(cfg.copyOf(12)) }
    }

    @Test fun tilesWriteCreatesFileWhenAbsent() {
        val b = MockBand()
        val cfg = tilesCfgFile(0, 6, 1, 255, 255)
        assertEquals(listOf(0, 6, 1, 255, 255), BandInstall.writeTilesCfg(client(b), cfg))
        assertArrayEquals(cfg, b.files[BandInstall.TILES_CFG])
    }

    @Test fun tilesWritePreservesUnknownOrCorruptExistingFile() {
        val replacement = tilesCfgFile(0, 6, 1, 255, 255)
        for (existing in listOf(tilesCfgFile(0, 6, 17, 255, 255), ByteArray(13))) {
            val b = MockBand(mutableMapOf(BandInstall.TILES_CFG to existing))
            val error = assertThrows(BandInstall.InstallException::class.java) { BandInstall.writeTilesCfg(client(b), replacement) }
            assertTrue(error.message!!.contains("nothing was written"))
            assertArrayEquals(existing, b.files[BandInstall.TILES_CFG])
        }
        val old = tilesCfgFile(0, 6, 255, 255, 255)
        val b = MockBand(mutableMapOf(BandInstall.TILES_CFG to old))
        BandInstall.writeTilesCfg(client(b), replacement)
        assertArrayEquals(replacement, b.files[BandInstall.TILES_CFG])
    }

    @Test fun interruptedWriteSaysHowToRecover() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Home")))
        val cut = object : java.io.OutputStream() {   // the link drops during the first data block
            var header = false
            override fun write(x: Int) = write(byteArrayOf(x.toByte()))
            override fun write(x: ByteArray, off: Int, len: Int) {
                if (header) throw java.io.IOException("socket closed")
                header = String(x, off, minOf(len, 6), Charsets.ISO_8859_1) == "33bin,"; b.output.write(x, off, len)
            }
        }
        val e = assertThrows(BandInstall.InstallException::class.java) { BandInstall.install(BandFiles(b.input, cut) { }, f3xFile("Home", seed = 9), 0, false) { } }
        assertTrue(e.message, e.message!!.contains("socket closed") && e.message!!.contains("restart the band"))
    }

    @Test fun listPausesAfterAPresentSlotButNotAfterAMissingOne() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("A"), "/user/hub/a05.f3x" to BandInstall.TOMBSTONE.copyOf()))
        val pauses = ArrayList<Long>(); val done = ArrayList<Int>()
        val table = BandInstall.list(client(b), { pauses += it }) { done += it }
        assertEquals(16, table.size)
        assertEquals(listOf(250L, 250L), pauses)                  // slots 0 and 5 exist; the 14 missing ones add no pause (BandFiles waits itself)
        assertEquals((1..16).toList(), done)
        pauses.clear()
        BandInstall.list(client(MockBand()), { pauses += it })
        assertEquals(listOf(BandFiles.RETRY_PAUSE_MS), pauses)    // a table with no file at all is scanned once more after the retry pause
    }
}
