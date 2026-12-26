// SPDX-License-Identifier: Apache-2.0
package dev.fit3.home

import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32
import org.junit.Assert.*
import org.junit.Test

class ReaderFormatTest {
    private fun doc(gen: Int, pages: Int, bytes: Int, added: Int = 0, title: String = "T") = ReaderFormat.Doc().also {
        it.gen = gen; it.pages = pages; it.bytes = bytes; it.added = added; it.ppc = 4; it.chunks = (pages + 3) / 4; it.hw = it.chunks; it.title = title
    }
    private fun lib(vararg d: ReaderFormat.Doc?): ReaderFormat.Library {
        val docs = Array(ReaderFormat.DOCS) { ReaderFormat.Doc() }
        d.forEachIndexed { i, x -> if (x != null) docs[i] = x }
        return ReaderFormat.Library(docs)
    }
    /** Reference LZ4 block decoder, independent of the encoder under test. */
    private fun unlz4(src: ByteArray, size: Int): ByteArray {
        val out = ByteArray(size); var i = 0; var o = 0
        while (i < src.size) {
            val t = src[i++].toInt() and 255; var lit = t shr 4
            if (lit == 15) { var x: Int; do { x = src[i++].toInt() and 255; lit += x } while (x == 255) }
            System.arraycopy(src, i, out, o, lit); i += lit; o += lit
            if (i >= src.size) break
            val off = (src[i].toInt() and 255) or ((src[i + 1].toInt() and 255) shl 8); i += 2
            var m = t and 15; if (m == 15) { var x: Int; do { x = src[i++].toInt() and 255; m += x } while (x == 255) }
            m += 4; for (k in 0 until m) { out[o] = out[o - off]; o++ }
        }
        assertEquals(size, o); return out
    }

    @Test fun metaRoundTripAndCrcMatchTheCFormat() {
        val d = doc(1234567, 9, 777_000, 42, "Moby Dick"); d.kind = 2; d.flags = 0
        val b = ReaderFormat.encodeMeta(d)
        assertEquals(72, b.size)
        val bb = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(0x314d4452, bb.int)
        val crc = CRC32(); crc.update(b, 8, 64)
        assertEquals(crc.value.toInt(), bb.int)
        val r = ReaderFormat.decodeMeta(b)!!
        assertEquals(d.gen, r.gen); assertEquals(d.bytes, r.bytes); assertEquals(d.added, r.added); assertEquals(d.pages, r.pages)
        assertEquals(d.ppc, r.ppc); assertEquals(d.chunks, r.chunks); assertEquals(d.hw, r.hw); assertEquals(2, r.kind); assertEquals("Moby Dick", r.title)
    }

    @Test fun damagedMetaIsRejected() {
        val b = ReaderFormat.encodeMeta(doc(5, 4, 100))
        assertNull(ReaderFormat.decodeMeta(null)); assertNull(ReaderFormat.decodeMeta(b.copyOf(71)))
        val c = b.copyOf(); c[20] = (c[20] + 1).toByte(); assertNull(ReaderFormat.decodeMeta(c))
        val m = b.copyOf(); m[0] = 0; assertNull(ReaderFormat.decodeMeta(m))
    }

    @Test fun stateRoundTrip() {
        val s = ReaderFormat.State(); s.clock = 9; s.gen[3] = 77; s.opened[3] = 5; s.page[3] = 12; s.flags[3] = ReaderFormat.DELETED
        val b = ReaderFormat.encodeState(s); assertEquals(256, b.size)
        val r = ReaderFormat.decodeState(b)!!
        assertEquals(9, r.clock); assertEquals(77, r.gen[3]); assertEquals(5, r.opened[3]); assertEquals(12, r.page[3]); assertEquals(ReaderFormat.DELETED, r.flags[3])
        assertNull(ReaderFormat.decodeState(b.copyOf(255)))
    }

    @Test fun pathsMatchTheBand() {
        assertEquals("/user/appdata/reader/m07.bin", ReaderFormat.metaPath(7))
        assertEquals("/user/appdata/reader/s03012.bin", ReaderFormat.chunkPath(3, 12))
        assertEquals("/user/appdata/reader/state.bin", ReaderFormat.STATE)
    }

    @Test fun lz4RoundTrips() {
        val flat = ByteArray(5000); val rnd = ByteArray(3000).also { java.util.Random(1).nextBytes(it) }
        val mixed = ByteArray(20000) { (if (it % 97 < 40) 0 else it * 7).toByte() }
        for (a in listOf(flat, rnd, mixed, ByteArray(1), ByteArray(13))) assertArrayEquals(a, unlz4(ReaderFormat.lz4(a), a.size))
        assertTrue(ReaderFormat.lz4(flat).size < 100)
    }

    @Test fun inkPageIsRecordWithLz4Payload() {
        val w = 5; val h = 3; val px = IntArray(w * h) { if (it % 2 == 0) 0xff000000.toInt() else -1 }
        val rec = ReaderFormat.inkPage(px, w, h)!!
        val bb = ByteBuffer.wrap(rec).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(1, bb.short.toInt()); assertEquals(w, bb.short.toInt()); assertEquals(h, bb.short.toInt()); assertEquals(0, bb.short.toInt())
        val len = bb.int; val crc = bb.int; assertEquals(rec.size - 16, len)
        val c = CRC32(); c.update(rec, 16, len); assertEquals(c.value.toInt(), crc)
        val raw = unlz4(rec.copyOfRange(16, rec.size), ((w + 1) / 2) * h)
        assertEquals(15, (raw[0].toInt() shr 4) and 15)          // black pixel, high nibble of an even x
        assertEquals(0, raw[0].toInt() and 15)                   // white pixel
    }

    @Test fun finePagePacksFourLevelsAndFillsTheBandsLimit() {
        val w = 5; val h = 2; val grey = intArrayOf(0, 85, 170, 255, 0); val px = IntArray(w * h) { val g = grey[it % w]; 0xff000000.toInt() or (g * 0x010101) }
        val rec = ReaderFormat.finePage(px, w, h)!!; val bb = ByteBuffer.wrap(rec).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(3, bb.short.toInt()); assertEquals(w, bb.short.toInt()); assertEquals(h, bb.short.toInt())
        val raw = unlz4(rec.copyOfRange(16, rec.size), 4)
        assertEquals(0b11100100, raw[0].toInt() and 255); assertEquals(0b11000000, raw[1].toInt() and 255); assertEquals(raw[0], raw[2])
        assertNotNull(ReaderFormat.finePage(IntArray(1184 * 1672) { -1 }, 1184, 1672))
    }

    @Test fun shadedTellsPhotosFromLetters() {
        val w = 400; val h = 400
        assertTrue(ReaderFormat.shaded(IntArray(w * h) { 0xff808080.toInt() }, w, h))
        assertFalse(ReaderFormat.shaded(IntArray(w * h) { if (it % 6 == 0) 0xff808080.toInt() else -1 }, w, h))      // thin grey strokes
        assertFalse(ReaderFormat.shaded(IntArray(w * h) { -1 }, w, h))
    }

    @Test fun inkPageRefusesWhatTheBandCannotHold() {
        assertNull(ReaderFormat.inkPage(IntArray(1000 * 1100), 1000, 1100))      // 550 KB of pixels > PIX_MAX
        assertNull(ReaderFormat.finePage(IntArray(1300 * 1700), 1300, 1700))
        val noisy = IntArray(800 * 500).also { val r = java.util.Random(3); for (i in it.indices) it[i] = r.nextInt() or 0xff000000.toInt() }
        // 800x500 = 200 KB raw: fits PIX_MAX, noise packs to more than PACK_MAX or not; either way it must not throw
        ReaderFormat.inkPage(noisy, 800, 500)
    }

    @Test fun colourPageLayoutAndTooLarge() {
        val w = 8; val h = 8; val px = IntArray(w * h) { 0xff336699.toInt() }
        val rec = ReaderFormat.colourPage(px, w, h) { q -> ByteArray(100) { 7 } }
        val bb = ByteBuffer.wrap(rec).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(2, bb.short.toInt()); assertEquals(w, bb.short.toInt()); assertEquals(h, bb.short.toInt())
        assertEquals(4608 + 100, bb.getInt(8)); assertEquals(16 + 4608 + 100, rec.size)
        try { ReaderFormat.colourPage(px, w, h) { ByteArray(ReaderFormat.PACK_MAX + 1) }; fail() } catch (e: IOException) { assertTrue(e.message!!.contains("too large")) }
    }

    @Test fun chunkLayout() {
        val p = ReaderFormat.Packed("Doc", 1, 4)
        val recs = (0 until 6).map { ReaderFormat.record(1, 2, 2, ByteArray(10 + it) { it.toByte() }).also { r -> p.add(r) } }
        assertEquals(2, p.chunkCount()); assertEquals(6, p.pages)
        assertEquals(recs.sumOf { it.size + 8L }, p.bytes)
        val c1 = ByteBuffer.wrap(p.chunk(1, 99)).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(0x31434452, c1.int); assertEquals(99, c1.int); assertEquals(4, c1.short.toInt()); assertEquals(2, c1.short.toInt())
        val o0 = c1.int; val o1 = c1.int; val o2 = c1.int
        assertEquals(12 + 4 * 3, o0); assertEquals(o0 + recs[4].size, o1); assertEquals(o1 + recs[5].size, o2)
        assertEquals(o2, p.chunk(1, 99).size)
        assertEquals(12 + 4 * 5 + recs.take(4).sumOf { it.size }, p.chunk(0, 1).size)
    }

    @Test fun beginTakesALeastRecentlyUsedSlotAndWritesBusy() {
        val l = lib(doc(10, 4, 1000, added = 5), doc(11, 4, 1000, added = 2))
        val s = l.begin(500, 1, 40_000_000)
        assertTrue(s >= 2)                                        // an empty slot, nobody evicted
        assertEquals(ReaderFormat.BUSY, l.docs[s].flags); assertEquals(0, l.docs[s].pages); assertTrue(l.dirty.contains(s))
        assertEquals(2, l.liveCount())
    }

    @Test fun evictsOldestWhenQuotaIsFull() {
        val l = lib(doc(10, 4, 600, added = 5), doc(11, 4, 600, added = 2), doc(12, 4, 600, added = 9))
        val out = l.evict(500, 1800)!!
        assertEquals(listOf(1), out)                              // oldest only
        assertEquals(listOf(1, 0, 2), l.evict(1300, 1800))
    }

    @Test fun noRoomWhenTheDocumentExceedsQuota() {
        val l = lib(doc(10, 4, 600))
        assertEquals(ReaderFormat.NO_ROOM, l.begin(2000, 1, 1000))
    }

    @Test fun countLimitEvictsOne() {
        val docs = Array(ReaderFormat.DOCS) { doc(100 + it, 4, 10, added = it + 1) }
        val l = ReaderFormat.Library(docs)
        val s = l.begin(10, 1, 40_000_000)
        assertEquals(0, s)                                        // the oldest one gives way
        assertEquals(ReaderFormat.DOCS - 1, l.liveCount())
    }

    @Test fun cleanFirstWhenLeftoversFillTheDisk() {
        val l = lib(doc(10, 4, 1000))
        for (i in 1 until ReaderFormat.DOCS) l.docs[i] = ReaderFormat.Doc().also { it.gen = 50 + i; it.bytes = 5_000_000; it.hw = 100 }   // removed, not yet cleaned by the band
        assertEquals(ReaderFormat.CLEAN_FIRST, l.begin(1_000_000, 1, 40_000_000))
    }

    @Test fun removeKeepsLeftoverUntilTheBandCleaned() {
        val l = lib(doc(10, 4, 4000))
        l.remove(0)
        assertFalse(l.live(0)); assertEquals(4000L, l.leftover(0)); assertTrue(l.dirty.contains(0))
        l.st.gen[0] = l.docs[0].gen; l.st.flags[0] = ReaderFormat.CLEANED
        assertEquals(0L, l.leftover(0))
    }

    @Test fun deletedByTheBandIsNotLive() {
        val l = lib(doc(10, 4, 4000))
        l.st.gen[0] = 10; l.st.flags[0] = ReaderFormat.DELETED
        assertFalse(l.live(0)); assertEquals(0L, l.used())
    }

    @Test fun releaseHandsABusySlotToTheBand() {
        val l = lib(); val s = l.begin(5000, 3, 40_000_000); l.dirty.clear()
        assertTrue(l.release())
        assertEquals(0, l.docs[s].flags and ReaderFormat.BUSY); assertTrue(l.docs[s].hw >= 3); assertTrue(l.leftover(s) >= 5000); assertTrue(l.dirty.contains(s))
        assertFalse(l.release())
    }

    @Test fun titleKeepsPrintableAscii() {
        assertEquals("My Book", ReaderFormat.title("My_Book", "x"))
        assertTrue(ReaderFormat.title("日本語", "Fallback").isNotEmpty())
        assertTrue(ReaderFormat.title("a".repeat(200), "x").length < ReaderFormat.TITLE)
    }

    @Test fun titlesKeepEverythingTheMetaFieldHolds() {
        val fits = "Boarding pass and hotel booking confirmatio"; assertEquals(ReaderFormat.TITLE - 1, fits.length)
        assertEquals(fits, ReaderFormat.title(fits, "Document"))
        val cut = ReaderFormat.title(fits + "n letter", "Document"); assertEquals(ReaderFormat.TITLE - 1, cut.length); assertTrue(cut.endsWith(".."))
    }
}
