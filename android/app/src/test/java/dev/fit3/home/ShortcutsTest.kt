package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import java.util.zip.CRC32

fun shortcutsCfgFile(vararg cells: Int): ByteArray {
    val body = "SCT1".toByteArray() + cells.map { it.toByte() }.toByteArray()
    val c = CRC32().apply { update(body) }.value
    return body + byteArrayOf(c.toByte(), (c shr 8).toByte(), (c shr 16).toByte(), (c shr 24).toByte())
}

private fun hex(s: String) = s.chunked(2).map { it.toInt(16).toByte() }.toByteArray()
private fun client(b: MockBand) = BandFiles(b.input, b.output) { }

class ShortcutsTest {
    private val E = ShortcutsModel.NONE

    @Test fun encodeMatchesGoldenBytes() {
        // python3: b"SCT1"+bytes(cells)+struct.pack("<I", zlib.crc32(...))
        assertArrayEquals(hex("5343543100010203040506072874a71b"), BandInstall.encodeShortcutsCfg(listOf(0, 1, 2, 3, 4, 5, 6, 7)))
        assertArrayEquals(hex("53435431ffffffffffffffffabc349b2"), BandInstall.encodeShortcutsCfg(ShortcutsModel.EMPTY))
        val mixed = listOf(3, 255, 15, 255, 0, 255, 255, 7)
        assertArrayEquals(hex("5343543103ff0fff00ffff0768a77c62"), BandInstall.encodeShortcutsCfg(mixed))
        assertEquals(mixed, BandInstall.decodeShortcutsCfg(hex("5343543103ff0fff00ffff0768a77c62")))
        assertArrayEquals(shortcutsCfgFile(3, 255, 15, 255, 0, 255, 255, 7), BandInstall.encodeShortcutsCfg(mixed))
    }

    @Test fun invalidInputsAreRefused() {
        fun bad(block: () -> Unit) = assertThrows(BandInstall.InstallException::class.java) { block() }
        val ok = BandInstall.encodeShortcutsCfg(listOf(1, 2, 3, 4, 5, 6, 7, 8))
        bad { BandInstall.encodeShortcutsCfg(listOf(1, 2, 3)) }
        bad { BandInstall.encodeShortcutsCfg(listOf(16, 0, 0, 0, 0, 0, 0, 0)) }
        bad { BandInstall.decodeShortcutsCfg(ok.copyOf(15)) }
        bad { BandInstall.decodeShortcutsCfg(ok.clone().also { it[0] = 'X'.code.toByte() }) }
        bad { BandInstall.decodeShortcutsCfg(ok.clone().also { it[5] = 9 }) }
        bad { BandInstall.decodeShortcutsCfg(shortcutsCfgFile(16, 0, 0, 0, 0, 0, 0, 0)) }
    }

    @Test fun writtenAndReadBack() {
        val cfg = shortcutsCfgFile(0, 6, 0xFF, 0xFF, 1, 2, 3, 4)
        val b = MockBand()
        assertEquals(listOf(0, 6, 0xFF, 0xFF, 1, 2, 3, 4), BandInstall.writeShortcutsCfg(client(b), cfg))
        assertArrayEquals(cfg, b.files["/user/shortcuts.cfg"])
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.writeShortcutsCfg(client(MockBand()), cfg.clone().also { it[15] = 0 }) }
    }

    @Test fun bandRequestShortcuts() {
        val cfg = shortcutsCfgFile(0, 6, 0xFF, 0xFF, 1, 2, 3, 4)
        val sha = BandInstall.sha256(cfg)
        val b = MockBand()
        val text = BandRequest.of("s", "SHORTCUTS", cfg, sha, null, false).perform(client(b)) { }
        assertTrue(text, text.contains("cell 1 slot 6") && text.contains("cell 2 empty"))
        assertArrayEquals(cfg, b.files["/user/shortcuts.cfg"])
        assertThrows(IllegalArgumentException::class.java) { BandRequest.of("s", "SHORTCUTS", cfg, "00", null, false) }
        val tiles = tilesCfgFile(0, 6, 255, 255, 255)
        assertThrows(IllegalArgumentException::class.java) { BandRequest.of("s", "SHORTCUTS", tiles, BandInstall.sha256(tiles), null, false) }
        val bad = shortcutsCfgFile(16, 0, 0, 0, 0, 0, 0, 0)
        assertThrows(IllegalArgumentException::class.java) { BandRequest.of("s", "SHORTCUTS", bad, BandInstall.sha256(bad), null, false) }
        assertThrows(IllegalArgumentException::class.java) { BandRequest.of("s", "SHORTCUTS", null, null, null, false) }
    }

    @Test fun optionsExcludeUsedAndSelf() {
        val names = listOf("A", "Shortcuts", "C", null, "E") + List(11) { null }
        val cells = listOf(0, E, 2, E, E, E, E, E)
        assertEquals(listOf(4), ShortcutsModel.options(names, cells, 1))
        assertEquals(listOf(0, 4), ShortcutsModel.options(names, cells, 0))
        // a stale current slot (3 holds no app any more) stays listed
        assertEquals(listOf(0, 3, 4), ShortcutsModel.optionsFor(names, listOf(3, E, 2, E, E, E, E, E), 0))
        // never read: all slots not used elsewhere
        val unread = List(16) { null as String? }
        assertEquals((0..15).filter { it != 5 }, ShortcutsModel.optionsFor(unread, listOf(E, 5, E, E, E, E, E, E), 0))
    }

    @Test fun setClearSwap() {
        val c = listOf(0, 1, E, E, E, E, E, 7)
        assertEquals(c, ShortcutsModel.set(c, 2, 1))              // used elsewhere: refused
        assertEquals(listOf(0, 1, 5, E, E, E, E, 7), ShortcutsModel.set(c, 2, 5))
        assertEquals(listOf(0, 9, E, E, E, E, E, 7), ShortcutsModel.set(c, 1, 9))
        assertEquals(c, ShortcutsModel.set(c, 8, 3)); assertEquals(c, ShortcutsModel.set(c, 2, 16))
        assertEquals(listOf(E, 1, E, E, E, E, E, 7), ShortcutsModel.clear(c, 0))
        assertEquals(listOf(1, 0, E, E, E, E, E, 7), ShortcutsModel.swap(c, 0, 1))
        assertEquals(listOf(0, 1, E, E, E, E, E, 7), ShortcutsModel.swap(ShortcutsModel.swap(c, 0, 7), 0, 7))
    }

    @Test fun moveShiftsTheCellsBetween() {
        val c = listOf(0, 1, 2, ShortcutsModel.NONE, 3, ShortcutsModel.NONE, ShortcutsModel.NONE, ShortcutsModel.NONE)
        assertEquals(listOf(1, 2, 0, ShortcutsModel.NONE, 3, ShortcutsModel.NONE, ShortcutsModel.NONE, ShortcutsModel.NONE), ShortcutsModel.move(c, 0, 2))
        assertEquals(listOf(3, 0, 1, 2, ShortcutsModel.NONE, ShortcutsModel.NONE, ShortcutsModel.NONE, ShortcutsModel.NONE), ShortcutsModel.move(c, 4, 0))
    }

    @Test fun neighbours() {
        val D = ShortcutsModel.Dir.values().associateBy { it.name }.let { m -> object { val UP = m["UP"]!!; val DOWN = m["DOWN"]!!; val LEFT = m["LEFT"]!!; val RIGHT = m["RIGHT"]!! } }
        assertNull(ShortcutsModel.neighbour(0, D.UP)); assertNull(ShortcutsModel.neighbour(0, D.LEFT))
        assertEquals(1, ShortcutsModel.neighbour(0, D.RIGHT)); assertEquals(2, ShortcutsModel.neighbour(0, D.DOWN))
        assertNull(ShortcutsModel.neighbour(1, D.RIGHT)); assertNull(ShortcutsModel.neighbour(2, D.LEFT))
        assertEquals(2, ShortcutsModel.neighbour(3, D.LEFT))
        assertNull(ShortcutsModel.neighbour(7, D.DOWN)); assertEquals(5, ShortcutsModel.neighbour(7, D.UP))
    }

    @Test fun fromBandAndSaved() {
        assertEquals(ShortcutsModel.EMPTY to true, ShortcutsModel.fromBand(null))
        assertEquals(ShortcutsModel.EMPTY to true, ShortcutsModel.fromBand(ByteArray(16)))
        assertEquals(listOf(1, 2, 3, 4, 5, 6, 7, 8) to false, ShortcutsModel.fromBand(shortcutsCfgFile(1, 2, 3, 4, 5, 6, 7, 8)))
        val c = listOf(0, 255, 3, 255, 15, 255, 255, 1)
        assertEquals(c, ShortcutsModel.decodeSaved(ShortcutsModel.encodeSaved(c)))
        assertNull(ShortcutsModel.decodeSaved(null)); assertNull(ShortcutsModel.decodeSaved("1,2")); assertNull(ShortcutsModel.decodeSaved("a,b,c,d,e,f,g,h"))
        assertNull(ShortcutsModel.decodeSaved("1,2,3,4,5,6,7,99")); assertNull(ShortcutsModel.decodeSaved("1,1,3,4,5,6,7,8"))
        assertEquals(ShortcutsModel.EMPTY, ShortcutsModel.decodeSaved(ShortcutsModel.encodeSaved(ShortcutsModel.EMPTY)))
    }
}
