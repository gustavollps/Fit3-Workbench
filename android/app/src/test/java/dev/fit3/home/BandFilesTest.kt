package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import java.io.ByteArrayInputStream
import java.io.InputStream
import java.io.OutputStream
import java.util.zip.CRC32

/** A scripted band: answers what the PC tools document, keeps files in a map. */
/** [lateTailAfterPolls] > 0: a missing-file reply arrives in two parts, the first 5 bytes at once and the rest only after that many calls to available() (bytes still in flight over RFCOMM). */
class MockBand(val files: MutableMap<String, ByteArray> = HashMap(), private val lateTailAfterPolls: Int = 0, private val refuseWrites: Boolean = false, private val readReplyOverride: String? = null, private val keepTailOnShortWrite: Boolean = false) {
    private var tail: ByteArray? = null; private var polls = 0
    /** A freshly reset band: no /user/hub folder, so a write into it gets the band's text "open error:-2, 331" instead of "330"; `01FI^MKDIR=/user/hub` creates it. */
    var hubMissing = false
    /** Folders that do not exist (an app data folder its band app has not created yet): a write into one gets "open error:-2, 331", as for [hubMissing]. */
    val missingDirs = HashSet<String>()
    private val replies = java.io.ByteArrayOutputStream()
    private var queue = ByteArray(0); private var pos = 0
    private var wPath = ""; private var wLen = 0; private var wBuf = java.io.ByteArrayOutputStream(); private var wOpen = false
    private var rData: ByteArray? = null; private var rAt = 0
    val log = ArrayList<String>()
    private fun reply(b: ByteArray) { queue = queue.copyOfRange(pos, queue.size) + b; pos = 0 }
    private fun reply(s: String) = reply(s.toByteArray())
    private fun be(n: Int) = byteArrayOf(0x40, (n shr 24).toByte(), (n shr 16).toByte(), (n shr 8).toByte(), n.toByte())
    val input = object : InputStream() {
        override fun read(): Int = if (pos < queue.size) queue[pos++].toInt() and 0xFF else -1
        override fun read(b: ByteArray, off: Int, len: Int): Int { if (pos >= queue.size) return -1; val n = minOf(len, queue.size - pos); System.arraycopy(queue, pos, b, off, n); pos += n; return n }
        override fun available(): Int { val t = tail; if (t != null && ++polls >= lateTailAfterPolls) { reply(t); tail = null }; return queue.size - pos }
    }
    val output = object : OutputStream() {
        override fun write(b: Int) = write(byteArrayOf(b.toByte()))
        override fun write(b: ByteArray, off: Int, len: Int) = handle(b.copyOfRange(off, off + len))
    }
    private fun handle(m: ByteArray) {
        val late = tail; if (late != null) { reply(late); tail = null }     // bytes still in flight arrive before whatever this command makes the band answer
        if (wOpen && wBuf.size() < wLen) {   // data block + crc32 LE
            val data = m.copyOf(m.size - 4); val crc = CRC32().apply { update(data) }.value
            val got = (m[m.size - 4].toLong() and 0xFF) or ((m[m.size - 3].toLong() and 0xFF) shl 8) or ((m[m.size - 2].toLong() and 0xFF) shl 16) or ((m[m.size - 1].toLong() and 0xFF) shl 24)
            if (got != crc) { reply("ERR"); return }
            wBuf.write(data); reply("310"); return
        }
        val s = String(m, Charsets.ISO_8859_1); log += s.take(40)
        when {
            s == "300" -> reply(if (refuseWrites) "AT^FI=ERR" else "300")
            s == "01FI^MKDIR=/user/hub\u0000" -> hubMissing = false
            s.startsWith("33bin,/user/hub/") && hubMissing -> reply("open error:-2, 331")
            s.startsWith("33bin,") && missingDirs.any { s.startsWith("33bin,$it/") } -> reply("open error:-2, 331")
            s.startsWith("33bin,") -> { val p = s.split(","); wPath = p[1]; wLen = p[2].toInt(); wBuf = java.io.ByteArrayOutputStream(); wOpen = true; reply("330") }
            s == "32" -> reply("320")
            s == "34" -> { val w = wBuf.toByteArray(); val old = files[wPath]
                files[wPath] = if (keepTailOnShortWrite && old != null && old.size > w.size) w + old.copyOfRange(w.size, old.size) else w; wOpen = false; reply("340") }
            s.startsWith("061") -> { val d = files[s.substring(3).trimEnd('\u0000')]; rData = d; rAt = 0
                if (readReplyOverride != null) reply(readReplyOverride) else if (d == null) { if (lateTailAfterPolls > 0) { reply("AT^FI"); tail = "=ERR\r\n".toByteArray(); polls = 0 } else reply("AT^FI=ERR") } else reply(be(d.size)) }
            s == "00AT^OTA_UPDATE" -> { /* the real band restarts without answering */ }
            s == "062" -> { val d = rData; if (d != null && rAt < d.size) { val n = minOf(1000, d.size - rAt); val blk = d.copyOfRange(rAt, rAt + n); rAt += n
                val sum = blk.fold(0L) { a, b -> a + (b.toLong() and 0xFF) }.toInt(); reply(be(n) + blk + be(sum).copyOfRange(1, 5)) } }
        }
    }
}

class BandFilesTest {
    private fun client(b: MockBand) = BandFiles(b.input, b.output) { }
    @Test fun writesThenReadsBackMultiBlock() {
        val b = MockBand(); val data = ByteArray(90_000) { (it * 7).toByte() }
        client(b).write("/user/x.bin", data)
        assertArrayEquals(data, b.files["/user/x.bin"])
        assertArrayEquals(data, client(b).read("/user/x.bin"))
    }
    @Test fun writeRightAfterMissingFileRead() {          // the phone-route failure of 2026-11-30: install into an empty slot read the slot, then wrote at once and got "AT^" for "300"
        val b = MockBand(lateTailAfterPolls = 3); val c = client(b)
        assertNull(c.read("/user/hub/a07.f3x"))
        c.write("/user/hub/a07.f3x", byteArrayOf(1, 2, 3))
        assertArrayEquals(byteArrayOf(1, 2, 3), b.files["/user/hub/a07.f3x"])
    }
    @Test fun failedWriteStartIsReportedAsNotStarted() {
        val bad = BandFiles(ByteArrayInputStream("AT^FI".toByteArray()), java.io.ByteArrayOutputStream()) { }
        assertThrows(BandFiles.WriteNotStarted::class.java) { bad.write("/user/x", byteArrayOf(1)) }
    }
    @Test fun missingFileIsNull() = assertNull(client(MockBand()).read("/user/nope"))
    @Test fun readRetryAsksAgainAfterThePauseOnlyWhenTheFirstReadIsNull() {
        val pauses = ArrayList<Long>()
        val band = MockBand(hashMapOf("/user/a" to byteArrayOf(1, 2, 3)))
        val files = BandFiles(band.input, band.output) { pauses.add(it) }
        assertArrayEquals(byteArrayOf(1, 2, 3), files.readRetry("/user/a"))
        assertFalse(pauses.contains(BandFiles.RETRY_PAUSE_MS))
        assertNull(files.readRetry("/user/nope"))
        assertTrue(pauses.contains(BandFiles.RETRY_PAUSE_MS))
    }
    @Test fun appListOfAnEmptyBandIsScannedTwiceAndAFilledOneOnce() {
        val pauses = ArrayList<Long>()
        val empty = MockBand(); val ef = BandFiles(empty.input, empty.output) { }
        assertTrue(BandInstall.list(ef, { pauses.add(it) }).all { it == null })
        assertEquals(listOf(BandFiles.RETRY_PAUSE_MS), pauses)
    }
    @Test fun unexpectedReadResponseIsAnErrorNotMissing() {
        val b = MockBand(readReplyOverride = "ERROR")
        assertThrows(BandFiles.BandException::class.java) { client(b).read("/user/nope") }
    }
    @Test fun unexpectedExistingConfigResponseNeverStartsWrite() {
        val b = MockBand(readReplyOverride = "ERROR")
        assertThrows(BandFiles.BandException::class.java) {
            BandInstall.writeTilesCfg(client(b), tilesCfgFile(0, 6, 255, 255, 255))
        }
        assertTrue(b.log.none { it == "300" })
    }
    @Test fun rejectsPathsOutsideUser() {
        org.junit.Assume.assumeFalse("a read-any probe build allows reading other paths", BuildConfig.PROBE_READ_ANY)
        assertThrows(IllegalArgumentException::class.java) { client(MockBand()).write("/system/x", byteArrayOf(1)) }
        assertThrows(IllegalArgumentException::class.java) { client(MockBand()).read("/etc/passwd") }
        assertThrows(IllegalArgumentException::class.java) { client(MockBand()).write("/user/a,b", byteArrayOf(1)) }
    }
    @Test fun failsOnUnexpectedAnswer() {
        val bad = BandFiles(ByteArrayInputStream("999".toByteArray()), java.io.ByteArrayOutputStream()) { }
        assertThrows(BandFiles.BandException::class.java) { bad.write("/user/x", byteArrayOf(1)) }
    }
    @Test fun todoFilesRoundTripThroughTheBand() {
        val lists = TodoFile.forBand(listOf(TodoList("Compras", listOf(false to "Pão", true to "Café"))))
        val b = MockBand(); client(b).write(TodoFile.DAT_PATH, TodoFile.encode(5, lists))
        assertNotNull(client(b).read(TodoFile.DAT_PATH))
    }
    @Test fun missingAppDataFolderIsReportedAndNothingIsSent() {
        val b = MockBand().also { it.missingDirs += MusicTransfer.DIR }
        val e = assertThrows(BandFiles.AppDataFolderMissing::class.java) { client(b).write(MusicTransfer.path(0), byteArrayOf(1, 2, 3)) }
        assertEquals("/user/appdata/music", e.folder)
        assertTrue(e is BandFiles.WriteNotStarted)
        assertNull(b.files[MusicTransfer.path(0)])
        assertTrue(b.log.none { it.startsWith("01FI^") })      // the companion never creates it: the band app does
        // a missing /user/hub stays HubFolderMissing, and another failure is not mistaken for a missing app data folder
        assertThrows(BandFiles.HubFolderMissing::class.java) { client(MockBand().also { it.hubMissing = true }).write("/user/hub/a00.f3x", byteArrayOf(1)) }
        assertFalse(runCatching { client(MockBand(refuseWrites = true)).write(MusicTransfer.path(0), byteArrayOf(1)) }.exceptionOrNull() is BandFiles.AppDataFolderMissing)
        // once the band app has created it, the same write lands
        b.missingDirs.clear(); client(b).write(MusicTransfer.path(0), byteArrayOf(1, 2, 3))
        assertArrayEquals(byteArrayOf(1, 2, 3), b.files[MusicTransfer.path(0)])
    }
    @Test fun appDataFolderOfAPath() {
        assertEquals("/user/appdata/music", BandFiles.appDataFolder("/user/appdata/music/t000.f3sb"))
        assertEquals("/user/appdata/music", BandFiles.appDataFolder("/user/appdata/music/a/b.bin"))
        assertNull(BandFiles.appDataFolder("/user/appdata/x.bin"))
        assertNull(BandFiles.appDataFolder("/user/appdata/"))
        assertNull(BandFiles.appDataFolder("/user/appdatax/music/t000.f3sb"))
        assertNull(BandFiles.appDataFolder("/user/hub/a00.f3x"))
    }
    @Test fun traceDoesNotExposeShortFileContentsOrPaths() {
        val b = MockBand(); val c = client(b); val trace = mutableListOf<String>()
        c.trace = { trace.add(it) }
        val data = "PRIVATE".toByteArray()
        c.write("/user/private.txt", data)
        assertArrayEquals(data, c.read("/user/private.txt"))
        val log = trace.joinToString("\n")
        assertTrue(trace.isNotEmpty())
        assertFalse(log.contains("PRIVATE"))
        assertFalse(log.contains("50 52 49 56 41 54 45"))
        assertFalse(log.contains("private.txt"))
    }
    @Test fun missingHubFolderIsReportedAndOnlyTheFixedMkdirRepairsIt() {
        val b = MockBand().also { it.hubMissing = true }
        val e = assertThrows(BandFiles.HubFolderMissing::class.java) { client(b).write("/user/hub/a00.f3x", byteArrayOf(1, 2, 3)) }
        assertTrue(e.message!!.contains("/user/hub"))
        assertTrue(b.log.none { it.startsWith("01FI^") })      // nothing is sent on its own
        // another folder's failure is not mistaken for it
        assertFalse(runCatching { client(MockBand()).write("/user/x", byteArrayOf(1)) }.exceptionOrNull() is BandFiles.HubFolderMissing)
        val c = client(b); c.createHubFolder()
        assertEquals(listOf("01FI^MKDIR=/user/hub\u0000"), b.log.filter { it.startsWith("01FI^") })
        c.write("/user/hub/a00.f3x", byteArrayOf(1, 2, 3))
        assertArrayEquals(byteArrayOf(1, 2, 3), b.files["/user/hub/a00.f3x"])
    }
    /** The factory-command policy (docs/band-storage.md): the only FI^ string in the app is the fixed MKDIR; AT^ is only the OTA command. */
    @Test fun noOtherFactoryCommandExistsInTheApp() {
        val src = java.io.File("src/main/java").walkTopDown().filter { it.extension == "kt" }.flatMap { f -> f.readLines().map { f.name to it } }
        val bad = src.filter { (_, l) -> Regex("FI\\^").containsMatchIn(l) && !l.contains("FI^MKDIR=/user/hub") && !l.trimStart().startsWith("*") && !l.trimStart().startsWith("//") && !l.trimStart().startsWith("/**") }.toList()
        assertTrue("unexpected FI^ strings: $bad", bad.isEmpty())
    }
}
