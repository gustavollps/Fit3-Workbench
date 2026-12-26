// SPDX-License-Identifier: Apache-2.0
package dev.fit3.home

import java.io.IOException
import org.junit.Assert.*
import org.junit.Test

class ReaderSyncTest {
    private class Fake : ReaderBand {
        val files = HashMap<String, ByteArray>(); val log = ArrayList<String>(); var failChunkAt = -1; var chunks = 0
        override fun read(path: String, limit: Int): ByteArray? = files[path]
        override fun write(path: String, data: ByteArray, progress: (Int, Int) -> Unit) {
            if (path.contains("/s") && failChunkAt >= 0 && chunks++ == failChunkAt) { failChunkAt = -1; throw IOException("link lost") }
            files[path] = data; log.add(path); progress(data.size, data.size)
        }
    }
    private fun sync(f: Fake) = ReaderSync(f, { false }, { })
    private fun packed(pages: Int, ppc: Int = 2, size: Int = 50): ReaderFormat.Packed {
        val p = ReaderFormat.Packed("Doc", 1, ppc); for (i in 0 until pages) p.add(ReaderFormat.record(1, 2, 2, ByteArray(size))); return p
    }
    private fun metaOf(f: Fake, slot: Int) = ReaderFormat.decodeMeta(f.files[ReaderFormat.metaPath(slot)])!!

    @Test fun writesBusyMetaThenChunksThenFinalMeta() {
        val f = Fake(); val s = sync(f)
        s.send(packed(5), 40_000_000)
        val m = ReaderFormat.metaPath(0)
        assertEquals(listOf(m, ReaderFormat.chunkPath(0, 0), ReaderFormat.chunkPath(0, 1), ReaderFormat.chunkPath(0, 2), m), f.log)
        val d = metaOf(f, 0); assertEquals(5, d.pages); assertEquals(0, d.flags); assertEquals(3, d.chunks); assertEquals("Doc", d.title)
        assertEquals(1, sync(f).entries().size)                   // a new connection sees it
    }

    @Test fun busyMetaIsWrittenBeforeAnyChunk() {
        val f = Fake(); f.failChunkAt = 0; val s = sync(f)
        try { s.send(packed(3), 40_000_000); fail() } catch (e: IOException) { }
        val d = metaOf(f, 0); assertEquals(ReaderFormat.BUSY, d.flags); assertEquals(0, d.pages)
    }

    @Test fun resumeContinuesAfterTheLastCompleteChunk() {
        val f = Fake(); f.failChunkAt = 2; val s = sync(f); val r = ReaderSync.Resume(); val p = packed(7)
        try { s.send(p, 40_000_000, {}, r); fail() } catch (e: IOException) { }
        assertEquals(2, r.next)
        val s2 = sync(f)                                          // reconnect: re-read from the band
        s2.send(p, 40_000_000, {}, r)
        val d = metaOf(f, 0); assertEquals(7, d.pages); assertEquals(0, d.flags)
        assertEquals(1, f.log.count { it == ReaderFormat.chunkPath(0, 0) })     // not sent twice
        assertEquals(1, s2.entries().size)
    }

    @Test fun tidyHandsAHalfSentDocumentToTheBand() {
        val f = Fake(); f.failChunkAt = 1; val s = sync(f)
        try { s.send(packed(6), 40_000_000); fail() } catch (e: IOException) { }
        val s2 = sync(f); assertTrue(s2.tidy())
        val d = metaOf(f, 0); assertEquals(0, d.flags); assertEquals(0, d.pages); assertTrue(d.bytes > 0); assertTrue(d.hw >= 3)
        assertEquals(0, s2.entries().size); assertFalse(s2.tidy())
    }

    @Test fun planNamesTheDocumentsThatWouldBeReplacedAndWritesNothing() {
        val f = Fake(); val s = sync(f)
        s.send(packed(2, size = 400), 5000);
        val before = f.log.size; val s2 = sync(f)
        val pl = s2.plan(4500, 1, 5000)
        assertTrue(pl.result >= 0); assertEquals(1, pl.evict.size); assertEquals("Doc", pl.evict[0].title)
        assertEquals(before, f.log.size); assertEquals(1, s2.entries().size)
        assertEquals(0, s2.plan(100, 1, 5000).evict.size)
    }

    @Test fun quotaIsEnforcedByThePhone() {
        val f = Fake(); val s = sync(f)
        try { s.send(packed(4, size = 400), 1000); fail() } catch (e: IOException) { assertTrue(e.message, e.message!!.contains("storage limit")) }
        assertTrue(f.log.isEmpty())
        assertEquals(ReaderFormat.NO_ROOM, s.plan(50_000, 1, 1000).result)
    }

    @Test fun emptyDocumentIsRefused() {
        try { sync(Fake()).send(packed(0), 40_000_000); fail() } catch (e: IOException) { }
    }

    @Test fun removeWritesADeadMetaAndKeepsTheSizeForCleaning() {
        val f = Fake(); val s = sync(f); s.send(packed(3), 40_000_000)
        val gen = s.entries()[0].gen; s.remove(gen)
        val d = metaOf(f, 0); assertEquals(0, d.pages); assertNotEquals(gen, d.gen); assertTrue(d.bytes > 0)
        assertEquals(0, sync(f).entries().size)
        try { s.remove(gen); fail() } catch (e: IOException) { }
    }

    @Test fun reusedSlotWaitsForTheBandToStopCleaning() {
        val f = Fake(); val pauses = ArrayList<Long>()
        val s = ReaderSync(f, { false }, { pauses.add(it) }); s.send(packed(2), 40_000_000); s.remove(s.entries()[0].gen)
        val s2 = ReaderSync(f, { false }, { pauses.add(it) }); pauses.clear()
        s2.send(packed(2), 40_000_000)
        assertTrue(pauses.contains(s2.waitMs))
    }

    @Test fun damagedMetaIsTreatedAsHalfSent() {
        val f = Fake(); f.files[ReaderFormat.metaPath(4)] = ByteArray(72) { 1 }
        val s = sync(f); assertTrue(s.tidy()); assertEquals(0, s.entries().size)
        assertEquals(0, metaOf(f, 4).pages)
    }

    @Test fun entriesAreLastReadFirstAndCarryTheReadingPosition() {
        val f = Fake(); val s = sync(f); s.send(packed(5), 40_000_000); s.send(packed(3), 40_000_000)
        assertEquals(listOf(1, 0), s.entries().map { it.slot }); assertEquals(listOf(0, 0), s.entries().map { it.page })      // never opened: newest first, no position
        val st = ReaderFormat.State(); st.clock = 99; st.gen[0] = metaOf(f, 0).gen; st.opened[0] = 99; st.page[0] = 3
        f.files[ReaderFormat.DIR + "/state.bin"] = ReaderFormat.encodeState(st)
        val e = sync(f).entries(); assertEquals(listOf(0, 1), e.map { it.slot }); assertEquals(listOf(4, 0), e.map { it.page })
    }
}
