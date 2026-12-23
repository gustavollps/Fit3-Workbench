package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class ReplyKeyboardTest {
    private fun hex(s: String) = s.chunked(2).map { it.toInt(16).toByte() }.toByteArray()
    private fun client(b: MockBand) = BandFiles(b.input, b.output) { }
    private fun crcField(f3x: ByteArray) = ReplyKeyboard.header(f3x)!!.crc

    @Test fun encodeMatchesIndependentVectors() {
        // python3: b = b"KBD1" + bytes([slot, 0, 0, 0]) + struct.pack("<I", hcrc); b += struct.pack("<I", zlib.crc32(b))
        assertArrayEquals(hex("4b42443103000000efbeadde14be8aaf"), ReplyKeyboard.encode(3, 0xDEADBEEFL))
        assertArrayEquals(hex("4b4244310f000000674523013ed335da"), ReplyKeyboard.encode(15, 0x01234567L))
        assertArrayEquals(hex("4b4244310000000000000000f4061b1a"), ReplyKeyboard.encode(0, 0L))
        assertEquals(ReplyKeyboard.Selection(3, 0xDEADBEEFL), ReplyKeyboard.decode(hex("4b42443103000000efbeadde14be8aaf")))
    }

    @Test fun invalidSelectionsAreRefusedLikeKbdCfgParse() {
        assertThrows(IllegalArgumentException::class.java) { ReplyKeyboard.encode(16, 0) }
        assertThrows(IllegalArgumentException::class.java) { ReplyKeyboard.encode(-1, 0) }
        assertThrows(IllegalArgumentException::class.java) { ReplyKeyboard.encode(0, 0x1_0000_0000L) }
        val ok = ReplyKeyboard.encode(3, 0xDEADBEEFL)
        assertNull(ReplyKeyboard.decode(null))
        assertNull(ReplyKeyboard.decode(ReplyKeyboard.NONE_MARKER))           // the None marker: wrong magic
        assertEquals(16, ReplyKeyboard.NONE_MARKER.size)
        assertNull(ReplyKeyboard.decode(ok.copyOf(15)))
        assertNull(ReplyKeyboard.decode(ok + 0))
        assertNull(ReplyKeyboard.decode(ok.clone().also { it[6] = 1 }))
        assertNull(ReplyKeyboard.decode(ok.clone().also { it[9] = 0 }))       // stored crc no longer matches its sum
        // slot 16 with a correct sum is still out of range
        val body = "KBD1".toByteArray() + byteArrayOf(16, 0, 0, 0, 0, 0, 0, 0)
        val c = java.util.zip.CRC32().apply { update(body) }.value
        assertNull(ReplyKeyboard.decode(body + ByteArray(4) { (c shr (8 * it)).toByte() }))
    }

    @Test fun choicesAreEveryInstalledAppKeyboardsFirstWithVersions() {
        val d = f3xFile("Reply stub"); val e = f3xFile("Counter")
        val index = BandApps.parseIndex("""{"apps":[
            {"file":"r.f3x","name":"Reply stub","size":${d.size},"sha256":"${BandInstall.sha256(d)}","kind":"test","bundled":false,"keyboard":true,"version":"1.0"},
            {"file":"c.f3x","name":"Counter","size":${e.size},"sha256":"${BandInstall.sha256(e)}","kind":"app","version":"2.1"}]}""")
        assertNull(index.problem)
        assertEquals(listOf(true, false), index.entries.map { it.keyboard })
        val table = MutableList<BandInstall.Slot?>(BandInstall.SLOTS) { null }
        table[2] = BandInstall.Slot("Counter", e.size, BandInstall.sha256(e))
        table[5] = BandInstall.Slot("My Keyboard Pro", 10, "00".repeat(32))      // not in the catalog: listed first by its name, version unknown
        table[7] = BandInstall.Slot("Reply stub", d.size, BandInstall.sha256(d))  // flagged keyboard in the catalog
        table[9] = BandInstall.Slot(null, 8)                                       // tombstone: not an app
        table[11] = BandInstall.Slot("Clock", 10)
        assertEquals(listOf(
            ReplyKeyboard.Choice(5, "My Keyboard Pro", null, true),
            ReplyKeyboard.Choice(7, "Reply stub", "1.0", true),
            ReplyKeyboard.Choice(2, "Counter", "2.1", false),
            ReplyKeyboard.Choice(11, "Clock", null, false)), ReplyKeyboard.choices(index, table))
        assertEquals(emptyList<ReplyKeyboard.Choice>(), ReplyKeyboard.choices(index, null))
    }

    @Test fun selectWritesTheSlotHeaderCrcAndReadsBack() {
        val app = f3xFile("Reply stub")
        val b = MockBand(mutableMapOf("/user/hub/a04.f3x" to app))
        val now = ReplyKeyboard.select(client(b), ReplyKeyboard.Choice(4, "Reply stub"))
        assertEquals(ReplyKeyboard.Current(ReplyKeyboard.State.OK, 4, "Reply stub"), now)
        assertArrayEquals(ReplyKeyboard.encode(4, crcField(app)), b.files[ReplyKeyboard.PATH])
        assertEquals(now, ReplyKeyboard.read(client(b)))
        // The slot is overwritten by another build: the stored header crc no longer matches ("Keyboard changed" on the band).
        b.files["/user/hub/a04.f3x"] = f3xFile("Reply stub", seed = 5)
        assertEquals(ReplyKeyboard.Current(ReplyKeyboard.State.CHANGED, 4, "Reply stub"), ReplyKeyboard.read(client(b)))
        b.files["/user/hub/a04.f3x"] = BandInstall.TOMBSTONE
        assertEquals(ReplyKeyboard.Current(ReplyKeyboard.State.CHANGED, 4, null), ReplyKeyboard.read(client(b)))
    }

    @Test fun noneWritesTheMarkerAndAStaleChoiceWritesNothing() {
        val b = MockBand(mutableMapOf("/user/hub/a01.f3x" to f3xFile("Counter")))
        assertEquals(ReplyKeyboard.State.NONE, ReplyKeyboard.read(client(b)).state)       // no file
        assertThrows(BandInstall.InstallException::class.java) { ReplyKeyboard.select(client(b), ReplyKeyboard.Choice(1, "Reply stub")) }
        assertThrows(BandInstall.InstallException::class.java) { ReplyKeyboard.select(client(b), ReplyKeyboard.Choice(2, "Reply stub")) }
        assertNull(b.files[ReplyKeyboard.PATH])
        assertEquals(ReplyKeyboard.Current(ReplyKeyboard.State.NONE), ReplyKeyboard.select(client(b), null))
        assertArrayEquals(ByteArray(16), b.files[ReplyKeyboard.PATH])
        assertEquals(ReplyKeyboard.State.NONE, ReplyKeyboard.read(client(b)).state)
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.writeKbdCfg(client(b), ByteArray(16) { 1 }) }
    }
}
