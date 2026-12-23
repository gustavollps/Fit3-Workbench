package dev.fit3.home

import java.nio.ByteBuffer
import java.nio.ByteOrder
import org.junit.Assert.*
import org.junit.Test

private val M = BandStorageManager

class BandStorageManagerTest {

    /** An encoder written from the layout in watch/stmfile.h, independent of the parser under test. */
    private fun result(seq: Long, status: Int = 0, op: Int = 1, offset: Int = 0, total: Int = 0, flags: Int = 0, code: Int = 0, ds: Long = 0, sum: Long = 0, visited: Long = 0,
                       ents: List<Triple<Int, String, Long>> = emptyList()): ByteArray {
        val b = ByteBuffer.allocate(M.RES_MAX).order(ByteOrder.LITTLE_ENDIAN)
        b.put("STR1".toByteArray()).putInt(seq.toInt()).put(status.toByte()).put(op.toByte()).putShort(offset.toShort()).putShort(ents.size.toShort()).putShort(total.toShort())
            .putShort(flags.toShort()).putShort(code.toShort()).putInt(ds.toInt()).putInt((ds ushr 32).toInt()).putInt(sum.toInt()).putInt(visited.toInt()).putInt(0)
        for ((f, n, s) in ents) b.put(f.toByte()).put(n.length.toByte()).putInt(s.toInt()).put(n.toByteArray())
        val body = b.array().copyOf(b.position())
        return ByteBuffer.allocate(body.size + 4).order(ByteOrder.LITTLE_ENDIAN).put(body).putInt(M.crc(body, body.size).toInt()).array()
    }

    @Test fun crcCheckValue() = assertEquals(0xCBF43926L, M.crc("123456789".toByteArray(), 9))

    @Test fun pathAllowlist() {
        listOf("/user", "/nand", "/user/hub", "/nand/a/b").forEach { assertTrue(it, M.pathOk(it)) }
        listOf("", "/", "/etc", "/user/", "/user//a", "/user/..", "/user/./a", "/usera", "/user/a b", "/user/" + "x".repeat(60)).forEach { assertFalse(it, M.pathOk(it)) }
        assertNull(M.parent("/user")); assertEquals("/user", M.parent("/user/hub")); assertEquals("/user/hub", M.parent("/user/hub/a"))
    }

    @Test fun requestLayout() {
        val r = M.request(0x01020304, 2, 33, "/user/hub")
        assertEquals(76, r.size)
        assertEquals("STQ1", String(r, 0, 4))
        assertArrayEquals(byteArrayOf(4, 3, 2, 1), r.copyOfRange(4, 8))
        assertEquals(2, r[8].toInt()); assertEquals(0, r[9].toInt()); assertEquals(33, r[10].toInt()); assertEquals(0, r[11].toInt())
        assertEquals("/user/hub", String(r, 12, 9)); assertEquals(0, r[21].toInt())
        assertEquals(M.crc(r, 72), ByteBuffer.wrap(r, 72, 4).order(ByteOrder.LITTLE_ENDIAN).int.toLong() and 0xffffffffL)
        assertThrows(IllegalArgumentException::class.java) { M.request(1, 1, 0, "/etc") }
    }

    @Test fun parseResult() {
        val r = M.parse(result(7, total = 2, flags = 1, ds = 5_000_000_000L, ents = listOf(Triple(1, "hub", 3000), Triple(0, "space.txt", 300))))!!
        assertEquals(7L, r.seq); assertEquals(2, r.total); assertTrue(r.more); assertFalse(r.partial); assertEquals(5_000_000_000L, r.dirSize)
        assertEquals(listOf(BandStorageManager.Entry("hub", true, 3000, false, false, false), BandStorageManager.Entry("space.txt", false, 300, false, false, false)), r.entries)
    }

    @Test fun damagedResultsAreIgnored() {
        val ok = result(1, ents = listOf(Triple(0, "a", 1)))
        assertNotNull(M.parse(ok))
        assertNull(M.parse(null)); assertNull(M.parse(ByteArray(10)))
        assertNull(M.parse(ok.copyOf().also { it[ok.size - 1] = (it[ok.size - 1] + 1).toByte() }))
        assertNull(M.parse(ok.copyOf().also { it[0] = 'X'.code.toByte() }))
        assertNull(M.parse(ok.copyOfRange(0, ok.size - 1)))
    }

    /** A band that answers from a list of names, paging 32 at a time, with the CRC-failing read and a stale result in front. */
    private class FakeBand(val names: List<String>, val answer: Boolean = true, val glitch: Boolean = false) {
        var res: ByteArray? = null; var reads = 0; val seqs = ArrayList<Long>()
        fun write(path: String, d: ByteArray) {
            assertEquals(M.REQ_PATH, path)
            val b = ByteBuffer.wrap(d).order(ByteOrder.LITTLE_ENDIAN); val seq = b.getInt(4).toLong() and 0xffffffffL; val off = b.getShort(10).toInt() and 0xffff
            seqs += seq
            if (!answer) return
            val page = names.drop(off).take(32)
            res = ByteBuffer.allocate(M.RES_MAX).let { _ ->
                val e = page.map { Triple(0, it, it.length.toLong()) }
                val bytes = ResultBuilder.build(seq, off, names.size, if (off + page.size < names.size) 1 else 0, e); bytes
            }
        }
        fun read(path: String, limit: Int): ByteArray? { assertEquals(M.RES_PATH, path); reads++; return if (glitch && reads == 1) res?.copyOf()?.also { it[20] = 9 } else res }
    }
    private object ResultBuilder {
        fun build(seq: Long, off: Int, total: Int, flags: Int, e: List<Triple<Int, String, Long>>): ByteArray {
            val b = ByteBuffer.allocate(M.RES_MAX).order(ByteOrder.LITTLE_ENDIAN)
            b.put("STR1".toByteArray()).putInt(seq.toInt()).put(0).put(1).putShort(off.toShort()).putShort(e.size.toShort()).putShort(total.toShort()).putShort(flags.toShort())
                .putShort(0).putInt(1234).putInt(0).putInt(0).putInt(0).putInt(0)
            for ((f, n, s) in e) b.put(f.toByte()).put(n.length.toByte()).putInt(s.toInt()).put(n.toByteArray())
            val body = b.array().copyOf(b.position())
            return ByteBuffer.allocate(body.size + 4).order(ByteOrder.LITTLE_ENDIAN).put(body).putInt(M.crc(body, body.size).toInt()).array()
        }
    }

    @Test fun listPagesThroughEveryEntry() {
        val names = (1..70).map { "f%02d".format(it) }; val band = FakeBand(names); val seq = BandStorageManager.Seq(5)
        val l = M.list(band::read, band::write, { }, "/user", seq::next)
        assertEquals(70, l.entries.size); assertEquals(3, band.seqs.size); assertEquals(3, band.seqs.toSet().size)
        assertEquals(1234L, l.dirSize); assertFalse(l.capped)
    }

    @Test fun aDamagedReadIsReadAgain() {
        val band = FakeBand(listOf("a"), glitch = true); val l = M.list(band::read, band::write, { }, "/user", BandStorageManager.Seq(1)::next)
        assertEquals(1, l.entries.size); assertTrue(band.reads >= 2)
    }

    @Test fun noAnswerMeansNotOpen() {
        val band = FakeBand(listOf("a"), answer = false)
        assertThrows(BandStorageManager.NotOpen::class.java) { M.list(band::read, band::write, { }, "/user", BandStorageManager.Seq(1)::next) }
    }

    @Test fun aStaleResultIsNotTaken() {
        val band = FakeBand(listOf("a")); band.res = ResultBuilder.build(99, 0, 1, 0, listOf(Triple(0, "old", 1)))
        val r = M.call(band::read, { p, d -> band.write(p, d); }, { }, 100, 1, 0, "/user")
        assertEquals("a", r.entries.single().name)
    }

    @Test fun refusalIsReported() {
        val denied = result(3, status = 2)
        val e = assertThrows(BandStorageManager.Refused::class.java) { M.call({ _, _ -> denied }, { _, _ -> }, { }, 3, 1, 0, "/user") }
        assertEquals(2, e.status)
    }

    private fun ent(n: String, size: Long, dir: Boolean = false) = BandStorageManager.Entry(n, dir, size, false, false, false)

    @Test fun sortBySizeIsLargestFirstThenName() {
        val l = listOf(ent("b", 5), ent("a", 5), ent("z", 900, dir = true), ent("y", 1, dir = true), ent("m", 0))
        assertEquals(listOf("z", "y", "a", "b", "m"), M.sorted(l, BandStorageManager.Sort.SIZE).map { it.name })
        assertEquals(M.sorted(l), M.sorted(l, BandStorageManager.Sort.SIZE))
    }

    @Test fun sortByNameIgnoresCaseFoldersFirst() {
        val l = listOf(ent("beta", 1), ent("Zdir", 9, dir = true), ent("alpha", 2), ent("Zed", 0), ent("Adir", 0, dir = true))
        assertEquals(listOf("Adir", "Zdir", "alpha", "beta", "Zed"), M.sorted(l, BandStorageManager.Sort.NAME).map { it.name })
    }

    @Test fun reversedSortsKeepFoldersFirst() {
        val l = listOf(ent("beta", 1), ent("Zdir", 9, dir = true), ent("alpha", 2), ent("Adir", 0, dir = true))
        assertEquals(listOf("Zdir", "Adir", "beta", "alpha"), M.sorted(l, BandStorageManager.Sort.NAME, desc = true).map { it.name })
        assertEquals(listOf("Adir", "Zdir", "beta", "alpha"), M.sorted(l, BandStorageManager.Sort.SIZE, desc = false).map { it.name })
    }

    @Test fun listReturnsTheBandsOrderForTheViewToSort() {
        val band = FakeBand(listOf("b", "a")); val l = M.list(band::read, band::write, { }, "/user", BandStorageManager.Seq(1)::next)
        assertEquals(listOf("b", "a"), l.entries.map { it.name })
    }

    @Test fun cacheKeepsListingsByPathAndDropsAStaleSumOnRefresh() {
        val c = BandStorageManager.Cache()
        assertNull(c.get("/user"))
        c.putListing(BandStorageManager.Listing("/user", listOf(ent("a", 1)), 1, false), 1000)
        c.putTree(BandStorageManager.Tree("/user", 50, 1, 3, false))
        assertEquals(50L, c.get("/user")!!.tree!!.sum); assertEquals(1000L, c.get("/user")!!.readAt)
        c.putTree(BandStorageManager.Tree("/nand", 7, 0, 1, false)); assertNull(c.get("/nand"))   // a sum without a listing is not stored
        c.putListing(BandStorageManager.Listing("/user", listOf(ent("a", 2)), 2, false), 2000)
        assertNull(c.get("/user")!!.tree); assertEquals(2000L, c.get("/user")!!.readAt); assertEquals(1, c.size())
        c.clear(); assertNull(c.get("/user"))
    }

    @Test fun deletableMirrorsTheBandRule() {
        assertTrue(M.deletable("/user/uploads/a.txt")); assertTrue(M.deletable("/user/music/x.mp3"))
        assertFalse(M.deletable("/nand/x")); assertFalse(M.deletable("/user")); assertFalse(M.deletable("/user/uploads/../x"))
        for (p in listOf("/user/hub", "/user/hub/app.f3x", "/user/ota/R390_WEB_FOTA.bin", M.REQ_PATH, M.RES_PATH, "/user/space.txt")) assertFalse(p, M.deletable(p))
        assertTrue(M.deletable("/user/hubby"))   // only the folder itself and below are protected
    }

    @Test fun uploadNamesAreBandSafe() {
        assertEquals("My_song__1_.mp3", M.uploadName("My song (1).mp3")); assertEquals("file", M.uploadName("...")); assertEquals("a.txt", M.uploadName("dir/a.txt"))
        assertEquals("hidden", M.uploadName(".hidden"))
        val long = M.uploadName("x".repeat(80) + ".flac"); assertEquals(M.UPLOAD_NAME_MAX, long.length); assertTrue(long.endsWith(".flac"))
    }

    @Test fun uploadLimits() {
        val margin = M.UPLOAD_FREE_MARGIN
        assertEquals(BandStorageManager.UploadProblem.EMPTY, M.uploadProblem(0, "a", emptySet(), 1L shl 30))
        assertEquals(BandStorageManager.UploadProblem.TOO_BIG, M.uploadProblem(M.UPLOAD_MAX + 1L, "a", emptySet(), 1L shl 30))
        val full = (1..M.UPLOAD_FILES_MAX).map { "f$it" }.toSet()
        assertEquals(BandStorageManager.UploadProblem.TOO_MANY, M.uploadProblem(10, "new", full, 1L shl 30))
        assertNull(M.uploadProblem(10, "f1", full, 1L shl 30))   // replacing a name does not add a file
        assertEquals(BandStorageManager.UploadProblem.SPACE_UNKNOWN, M.uploadProblem(10, "a", emptySet(), null))
        assertEquals(BandStorageManager.UploadProblem.NO_SPACE, M.uploadProblem(10, "a", emptySet(), margin + 9))
        assertNull(M.uploadProblem(10, "a", emptySet(), margin + 10))
    }

    @Test fun deleteAndMkupRequestsCarryTheirOps() {
        val r = M.request(7, M.OP_DELETE, 0, "/user/uploads/a.txt")
        assertEquals(M.OP_DELETE, r[8].toInt()); assertEquals(M.REQ_SIZE, r.size)
        assertEquals(M.OP_MKUP, M.request(8, M.OP_MKUP, 0, M.UPLOAD_DIR)[8].toInt())
        assertThrows(IllegalArgumentException::class.java) { M.delete({ _, _ -> null }, { _, _ -> }, { }, "/user/hub/x.f3x", 1) }
    }

    @Test fun uploadTreeFoldersAndDownloads() {
        val M = BandStorageManager
        assertEquals("/user/uploads", M.uploadTarget("/user")); assertEquals("/user/uploads", M.uploadTarget("/user/uploads2")); assertEquals("/user/uploads/a", M.uploadTarget("/user/uploads/a"))
        assertTrue(M.canMakeFolderIn("/user/uploads")); assertTrue(M.canMakeFolderIn("/user/uploads/a/b")); assertFalse(M.canMakeFolderIn("/user/uploads/a/b/c")); assertFalse(M.canMakeFolderIn("/user")); assertFalse(M.canMakeFolderIn("/nand"))
        for (viewed in listOf("/user", "/nand", "/user/sync")) assertTrue("New folder outside the upload tree goes to /user/uploads", M.canMakeFolderIn(M.uploadTarget(viewed)))
        assertEquals("My_folder", M.folderName("  My folder ")); assertNull(M.folderName("   ")); assertNull(M.folderName("")); assertEquals("file", M.folderName("file"))
        assertTrue(M.downloadable("/user/uploads/a.mp3", 10)); assertFalse(M.downloadable("/nand/x", 10)); assertFalse(M.downloadable("/user/x", 0)); assertFalse(M.downloadable("/user/x", M.DOWNLOAD_MAX + 1L))
        val r = M.request(7, M.OP_MKDIR, 0, "/user/uploads/a")
        assertEquals(5, r[8].toInt()); assertEquals("/user/uploads/a", String(r, 12, 15, Charsets.US_ASCII))
        assertThrows(IllegalArgumentException::class.java) { M.makeFolder({ _, _ -> null }, { _, _ -> }, {}, "/user/uploads/a/b/c/d", 1) }
        assertThrows(IllegalArgumentException::class.java) { M.makeFolder({ _, _ -> null }, { _, _ -> }, {}, "/user/hub/x", 1) }
    }

    /** App-folder MKDIR mirrors watch/stmfile.h stm_mkdir_ok (the app data root and one safe name below it); the version gate lets unknown builds through. */
    @Test fun appFoldersAndTheVersionGate() {
        assertTrue(M.appFolder("/user/appdata") && M.appFolder("/user/appdata/music") && M.appFolder("/user/appdata/map"))
        assertFalse(M.appFolder("/user/appdata/music/x") || M.appFolder("/user/appdata/") || M.appFolder("/user/appdata/.x") || M.appFolder("/user/appdata2")
            || M.appFolder("/user/appdata/a b") || M.appFolder("/user/hub"))
        assertThrows(IllegalArgumentException::class.java) { M.makeAppFolder({ _, _ -> null }, { _, _ -> }, {}, "/user/appdata/a/b", 1) }
        assertFalse(M.capable("1.4")); assertTrue(M.capable(M.MIN_VERSION)); assertTrue(M.capable("1.10")); assertTrue(M.capable(null))
    }

    @Test fun moveRequestLayout() {
        val r = M.request2(0x01020304, "/user/uploads/a.txt", "/user/uploads/b.txt")
        assertEquals(136, r.size); assertEquals(M.REQ2_SIZE, r.size)
        assertEquals("STQ2", String(r, 0, 4))
        assertArrayEquals(byteArrayOf(4, 3, 2, 1), r.copyOfRange(4, 8))
        assertEquals(6, r[8].toInt()); assertEquals(0, r[9].toInt()); assertEquals(0, r[10].toInt()); assertEquals(0, r[11].toInt())
        assertEquals("/user/uploads/a.txt", String(r, 12, 19)); assertEquals(0, r[31].toInt())
        assertEquals("/user/uploads/b.txt", String(r, 72, 19)); assertEquals(0, r[91].toInt())
        assertEquals(M.crc(r, 132), ByteBuffer.wrap(r, 132, 4).order(ByteOrder.LITTLE_ENDIAN).int.toLong() and 0xffffffffL)
        assertThrows(IllegalArgumentException::class.java) { M.request2(1, "/user/a", "/etc/a") }
    }

    @Test fun movableNeedsTwoDeletablePathsThatDiffer() {
        assertTrue(M.movable("/user/a.txt", "/user/b.txt"))
        assertTrue(M.movable("/user/musicidx.bin", "/user/appdata/music/idx.bin"))
        assertFalse(M.movable("/user/a.txt", "/user/a.txt"))
        listOf("/user/hub/x", "/user/ota/R390_WEB_FOTA.bin", M.REQ_PATH, M.RES_PATH, "/user/space.txt", "/nand/a", "/user").forEach {
            assertFalse(it, M.movable("/user/a.txt", it)); assertFalse(it, M.movable(it, "/user/a.txt"))
        }
        assertThrows(IllegalArgumentException::class.java) { M.move({ _, _ -> null }, { _, _ -> }, { }, "/user/hub/a", "/user/a", 1) }
    }

    @Test fun moveWritesTheLongRequestAndReportsAnExistingTarget() {
        var written: ByteArray? = null
        val exists = result(9, status = 9, op = 6)
        val e = assertThrows(BandStorageManager.Refused::class.java) {
            M.move({ _, _ -> exists }, { p, d -> assertEquals(M.REQ_PATH, p); written = d }, { }, "/user/a.txt", "/user/b.txt", 9)
        }
        assertEquals(9, e.status); assertEquals(136, written!!.size); assertEquals(6, written!![8].toInt())
        val ok = result(10, op = 6)
        M.move({ _, _ -> ok }, { _, _ -> }, { }, "/user/a.txt", "/user/b.txt", 10)
    }
    /** The simple view shows only the folders our band apps write, under /user where Up stops; Advanced is the whole of /user and /nand. */
    @Test fun simpleViewStaysInTheAppFolders() {
        assertEquals(listOf("/user/hub", "/user/appdata", "/user/uploads"), M.APP_ROOTS)
        assertTrue(M.visible("/user/appdata/music", false)); assertTrue(M.visible("/user", false)); assertFalse(M.visible("/user/sync", false)); assertFalse(M.visible("/nand", false)); assertFalse(M.visible("/nand/system", false))
        assertFalse(M.visible("/user/appdataX", false)); assertTrue(M.visible("/nand/system", true))
        assertEquals("/user", M.parent("/user/appdata", false)); assertNull(M.parent("/user", false)); assertNull(M.parent("/user", true)); assertNull(M.parent("/nand", true)); assertEquals("/user/appdata", M.parent("/user/appdata/todo", false)); assertNull(M.parent("/user/kbd.cfg", false))
        assertEquals("/user", M.parent("/user/appdata", true))
    }
    /** A job's result glows the button of the device its folder is on. */
    @Test fun rootOfTellsTheDevice() {
        assertEquals("/user", M.rootOf("/user")); assertEquals("/user", M.rootOf("/user/hub/x"))
        assertEquals("/nand", M.rootOf("/nand")); assertEquals("/nand", M.rootOf("/nand/log"))
        assertEquals(null, M.rootOf("/userdata"))
    }
    /** The simple view's top always has the three folders as rows, with the band's sizes when /user was read, and hides every other folder and file. */
    @Test fun simpleTopIsTheThreeFoldersOnly() {
        fun e(name: String, dir: Boolean, size: Long) = BandStorageManager.Entry(name, dir, size, cut = false, failed = false, other = false)
        val none = M.simpleTop(null)
        assertEquals(listOf("hub", "appdata", "uploads"), none.map { it.name }); assertTrue(none.all { it.dir && it.size == M.SIZE_UNKNOWN })
        val read = M.simpleTop(BandStorageManager.Listing("/user", listOf(e("kbd.cfg", false, 9), e("sync", true, 8), e("appdata", true, 700), e("hub", true, 0), e("uploads", false, 5)), 14, false))
        assertEquals(listOf("hub" to 0L, "appdata" to 700L, "uploads" to M.SIZE_UNKNOWN), read.map { it.name to it.size }); assertTrue(read.all { it.dir })
        assertEquals(M.APP_ROOTS, read.map { M.child(M.SIMPLE_TOP, it.name) })
    }

    /** A band answering every request it is given (the seq of the last request written), counting the MKDIR paths. */
    private class MkdirBand(val answer: Boolean = true) {
        val made = mutableListOf<String>(); var last = 0L
        fun write(p: String, d: ByteArray) {
            assertEquals(M.REQ_PATH, p); val b = ByteBuffer.wrap(d).order(ByteOrder.LITTLE_ENDIAN)
            last = b.getInt(4).toLong() and 0xffffffffL; assertEquals(5, d[8].toInt())
            made += String(d, 12, 60, Charsets.US_ASCII).trimEnd('\u0000')
        }
    }

    /** A write into a missing app folder: the Storage manager creates /user/appdata and the folder, then the write runs once more. */
    @Test fun aMissingAppFolderIsCreatedThenTheWriteRepeated() {
        val band = MkdirBand(); var calls = 0
        val r = M.withAppFolder({ _, _ -> result(band.last, op = 5) }, band::write, { }, "To-do") {
            if (calls++ == 0) throw BandFiles.AppDataFolderMissing("/user/appdata/todo"); "sent"
        }
        assertEquals("sent", r); assertEquals(2, calls); assertEquals(listOf("/user/appdata", "/user/appdata/todo"), band.made)
    }

    /** No Storage manager on screen: one attempt, then a message naming both ways out; nothing is written twice. */
    @Test fun noStorageManagerSaysWhatToOpen() {
        val band = MkdirBand(); var calls = 0
        val e = assertThrows(BandStorageManager.AppFolderStillMissing::class.java) {
            M.withAppFolder({ _, _ -> null }, band::write, { }, "To-do") { calls++; throw BandFiles.AppDataFolderMissing("/user/appdata/todo") }
        }
        assertEquals(1, calls); assertEquals(listOf("/user/appdata"), band.made)
        assertTrue(e.message!!.contains("To-do") && e.message!!.contains("Storage manager") && e.message!!.contains("/user/appdata/todo"))
        assertThrows(BandFiles.BandException::class.java) { M.withAppFolder({ _, _ -> null }, band::write, { }, "x") { throw BandFiles.BandException("other") } }
    }

    private fun hashResult(seq: Long, digest: ByteArray, bytes: Long, size: Long, ms: Long, flags: Int = 8): ByteArray {
        val b = ByteBuffer.allocate(M.RES_MAX).order(ByteOrder.LITTLE_ENDIAN)
        b.put("STR1".toByteArray()).putInt(seq.toInt()).put(0).put(M.OP_HASH.toByte()).putShort(0).putShort(0).putShort(0).putShort(flags.toShort()).putShort(0)
            .putInt(bytes.toInt()).putInt(0).putInt(ms.toInt()).putInt(size.toInt()).putInt(0).put(digest)
        val body = b.array().copyOf(b.position())
        return ByteBuffer.allocate(body.size + 4).order(ByteOrder.LITTLE_ENDIAN).put(body).putInt(M.crc(body, body.size).toInt()).array()
    }

    @Test fun hashAnswerCarriesTheDigestAfterTheHead() {
        val dg = ByteArray(32) { (it * 5 + 1).toByte() }
        var polls = 0; var req: ByteArray? = null
        val h = M.hash({ _, _ -> if (++polls < 3) result(1, op = M.OP_LIST) else hashResult(77L, dg, 1000, 1000, 4321) }, { _, d -> req = d }, { }, "/user/ota/R390_WEB_FOTA.bin", 77, tries = 5)
        assertEquals(dg.joinToString("") { "%02x".format(it.toInt() and 0xff) }, h.sha256)
        assertEquals(1000L, h.bytes); assertEquals(1000L, h.size); assertEquals(4321L, h.elapsedMs); assertTrue(h.eof)
        assertEquals(M.OP_HASH, req!![8].toInt())
    }

    @Test fun hashAnswerWithoutDigestOrWithEntriesIsDamaged() {
        assertNull(M.parse(result(5, op = M.OP_HASH, ents = listOf(Triple(0, "a", 1L)))))
    }

    @Test fun anOlderStorageManagerRefusesHashAtOnce() {
        val e = assertThrows(BandStorageManager.Refused::class.java) { M.hash({ _, _ -> result(9, status = 4, op = M.OP_HASH) }, { _, _ -> }, { }, "/user/ota/R390_WEB_FOTA.bin", 9, tries = 3) }
        assertTrue(e.message!!.contains("update it"))
    }

    @Test fun pingFailsFastWhenNothingAnswersAndPassesOnARefusal() {
        var calls = 0
        assertThrows(BandStorageManager.NotOpen::class.java) { M.ping({ _, _ -> calls++; null }, { _, _ -> }, { }, 5) }
        assertEquals(20, calls)
        M.ping({ _, _ -> result(6, status = 2, op = M.OP_LIST) }, { _, _ -> }, { }, 6)
    }
}
