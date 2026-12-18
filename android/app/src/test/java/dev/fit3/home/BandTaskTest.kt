package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BandTaskTest {
    private val app = f3xFile("Todo")
    private fun sha(b: ByteArray) = BandInstall.sha256(b)

    @Test fun acceptsAValidInstall() {
        val r = BandRequest.of("t1", "INSTALL", app, sha(app).uppercase(), 6, true)
        assertEquals(6, r.slot); assertTrue(r.force)
    }

    @Test fun refusesBadRequestsBeforeTheBand() {
        fun bad(block: () -> Unit) = assertThrows(IllegalArgumentException::class.java) { block() }
        bad { BandRequest.of(null, "LIST", null, null, null, false) }
        bad { BandRequest.of("a b", "LIST", null, null, null, false) }
        bad { BandRequest.of("t", "FORMAT", null, null, null, false) }
        bad { BandRequest.of("t", "REMOVE", null, null, null, false) }
        bad { BandRequest.of("t", "LIST", null, null, 16, false) }
        bad { BandRequest.of("t", "INSTALL", null, null, null, false) }
        bad { BandRequest.of("t", "INSTALL", app, "00", null, false) }
        val junk = byteArrayOf(1, 2, 3)
        bad { BandRequest.of("t", "INSTALL", junk, sha(junk), null, false) }
        val cfg = tilesCfgFile(0, 6, 16, 0xFF, 0xFF)
        bad { BandRequest.of("t", "TILES", cfg, sha(cfg), null, false) }
    }

    @Test fun performsAgainstTheMockBand() {
        val b = MockBand()
        val progress = ArrayList<Int>()
        val text = BandRequest.of("t", "INSTALL", app, sha(app), null, false).perform(BandFiles(b.input, b.output) { }, progress = { progress += it }) { }
        assertTrue(text, text.startsWith("installed \"Todo\" in slot 0"))
        assertEquals(100, progress.last()); assertTrue(progress.dropLast(1).all { it < 100 })
        assertTrue(progress.zipWithNext().all { (a, b) -> a <= b })
        assertArrayEquals(app, b.files["/user/hub/a00.f3x"])
        val cfg = tilesCfgFile(0, 6, 0xFF, 0xFF, 0xFF)
        b.files[BandInstall.TILES_CFG] = tilesCfgFile(0, 0xFF, 0xFF, 0xFF, 0xFF)
        assertTrue(BandRequest.of("u", "TILES", cfg, sha(cfg), null, false).perform(BandFiles(b.input, b.output) { }) { }.contains("together slot 6"))
    }

    private fun log(): Pair<BandTaskLog, () -> String?> { var saved: String? = null; return BandTaskLog({ saved }, { saved = it }, keep = 3) to { saved } }

    @Test fun logKeepsNewestFirstAndReplacesByTask() {
        val (l, _) = log()
        for (i in 1..4) l.put(TaskRecord("t$i", "LIST", TaskState.DONE, "d$i", i.toLong(), i.toLong()))
        l.put(TaskRecord("t3", "LIST", TaskState.FAILED, "again", 9))
        assertEquals(listOf("t3", "t4", "t2"), l.all().map { it.task })
        assertEquals("t3", l.status(null, emptySet())?.task)
        assertEquals(TaskState.DONE, l.status("t2", emptySet())?.state)
        assertNull(l.status("t1", emptySet()))
    }

    @Test fun runningTaskOfADeadProcessReadsInterrupted() {
        val (l, _) = log()
        l.put(TaskRecord("t", "INSTALL", TaskState.RUNNING, "", 1))
        assertEquals(TaskState.RUNNING, l.status("t", setOf("t"))?.state)
        assertEquals(TaskState.INTERRUPTED, l.status("t", emptySet())?.state)
    }

    @Test fun statusTextStartsWithParsableLine() {
        val t = TaskRecord("20261130-1-ab", "LIST", TaskState.DONE, "slot  0  Home\nslot  1  -", 5, 6).text()
        assertTrue(t.startsWith("task=20261130-1-ab state=DONE action=LIST started=5 finished=6\nslot  0  Home"))
    }

    @Test fun damagedLogReadsEmpty() = assertTrue(BandTaskLog({ "not json" }, { }).all().isEmpty())

    @Test fun pcLinkIsLiveForTenSecondsAfterContact() {
        assertEquals(PcLink.Link.NEVER, PcLink.link(1_000, 0))
        assertEquals(PcLink.Link.CONNECTED, PcLink.link(20_000, 12_000))
        assertEquals(PcLink.Link.IDLE, PcLink.link(30_000, 12_000))
        assertEquals(PcLink.Link.IDLE, PcLink.link(13_000, 12_000, ended = 12_500))      // the PC said it was done
        assertEquals(PcLink.Link.CONNECTED, PcLink.link(14_000, 13_000, ended = 12_500)) // a later contact is a new session
        assertTrue(PcLink.keepScreenOn(30_000, 12_000, 0, taskActive = true))
        assertTrue(PcLink.keepScreenOn(13_000, 12_000, 0, taskActive = false))
        assertFalse(PcLink.keepScreenOn(30_000, 12_000, 0, taskActive = false))
        assertFalse(PcLink.keepScreenOn(13_000, 12_000, 12_500, taskActive = false))
    }
}

class NoticeHistoryTest {
    @Test fun summarizesRecords() {
        val d = ByteArray(NoticeHistory.RECORD * 2 + 5)
        d[NoticeHistory.RECORD] = '#'.code.toByte()
        d[NoticeHistory.RECORD + 0x124] = 0x39; d[NoticeHistory.RECORD + 0x125] = 0x30
        "Home controls".toByteArray().copyInto(d, NoticeHistory.RECORD + 0x20)
        val s = NoticeHistory.summarize(d)
        assertTrue(s, s.startsWith("records=2 rest=5"))
        assertTrue(s, s.contains("#1 type=23/00 +118=0 +124=12345 Home controls"))
    }

    @Test fun acceptsTheNoticesAction() {
        assertEquals("NOTICES", BandRequest.of("t", "NOTICES", null, null, null, false).action)
    }
}

class BandFileReadTest {
    @Test fun probeReadsAnyAbsolutePathOnlyWhenEnabled() {
        assertFalse(BandFiles.probeReadable("/nand/system/wf/wf1/setting.bin", enabled = false))
        assertTrue(BandFiles.probeReadable("/nand/system/wf/wf1/setting.bin", enabled = true))
        assertFalse(BandFiles.probeReadable("relative/path", enabled = true))
        assertTrue(BandFiles.readable("/nand/system/wf/wf1/setting.bin"))   // stock faces are on the committed allowlist
        assertFalse(BandFiles.readable("/nand/system/other/x.bin"))
    }

    private fun client(b: MockBand) = BandFiles(b.input, b.output) { }

    @Test fun readsATextFileAndKeepsTheRawBytes() {
        val b = MockBand(); val log = "map_app 1\nload ok roads 3\n".toByteArray(); b.files["/user/mapapp.txt"] = log
        var saved: Pair<String, ByteArray>? = null
        val r = BandRequest.of("t", "READ", null, null, null, false, "/user/mapapp.txt")
        val text = r.perform(client(b), { n, d -> saved = n to d }) { }
        assertTrue(text, text.startsWith("read /user/mapapp.txt: 26 bytes, sha256 "))
        assertTrue(text, text.endsWith("map_app 1\nload ok roads 3\n"))
        assertEquals("mapapp.txt", saved!!.first); assertArrayEquals(log, saved!!.second)
    }

    @Test fun cutsLongTextAndDumpsBinary() {
        val long = ByteArray(BandFileRead.INLINE_TEXT + 40) { 'a'.code.toByte() }
        assertTrue(BandFileRead.render(long).endsWith("(+40 more bytes in the app's files/bandread/)"))
        val bin = BandFileRead.render(byteArrayOf(0x46, 0x33, 0, 0x58, 1))
        assertTrue(bin, bin.startsWith("binary:\n000000  46 33 00 58 01"))
        assertEquals("(empty)", BandFileRead.render(ByteArray(0)))
        assertEquals("abc", BandFileRead.render("abc\u0000\u0000".toByteArray()))
    }

    @Test fun missingFileFails() {
        assertThrows(BandFiles.BandException::class.java) { BandRequest.of("t", "READ", null, null, null, false, "/user/none.txt").perform(client(MockBand()), { _, _ -> }) { } }
    }

    @Test fun refusesPathsOutsideWhatTheBandServiceAllows() {
        org.junit.Assume.assumeFalse("a read-any probe build allows other paths", BuildConfig.PROBE_READ_ANY)
        fun bad(p: String?) = assertThrows(IllegalArgumentException::class.java) { BandRequest.of("t", "READ", null, null, null, false, p) }
        bad(null); bad(""); bad("/etc/passwd"); bad("/user/../nand/x"); bad("/user/a b"); bad("/user/" + "x".repeat(130)); bad("/nand/other.txt")
        assertEquals("READ", BandRequest.of("t", "READ", null, null, null, false, "/nand/user/notice_history_data.txt").action)
    }
}
