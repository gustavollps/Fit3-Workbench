package dev.fit3.home

import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32
import org.junit.Assert.*
import org.junit.Test

class MusicIndexTest {
    private fun seal(p: ByteArray): ByteArray {
        ByteBuffer.wrap(p).order(ByteOrder.LITTLE_ENDIAN).putInt(p.size - 4, CRC32().apply { update(p, 0, p.size - 4) }.value.toInt())
        return p
    }
    private fun fixture(): ByteArray {
        val p = ByteArray(MusicIndex.BYTES)
        val b = ByteBuffer.wrap(p).order(ByteOrder.LITTLE_ENDIAN)
        b.putInt(0x494d3346).put(1).put(MusicIndex.RECORD.toByte()).putShort(MusicTransfer.SLOTS.toShort())
        for (i in 0 until MusicTransfer.SLOTS) b.putInt(MusicIndex.HEADER + i * MusicIndex.RECORD + 4, -1)
        val at = MusicIndex.HEADER + 200 * MusicIndex.RECORD
        p[at] = MusicIndex.State.HEADER_OK.ordinal.toByte(); p[at + 1] = 1
        val h = at + 8
        "F3SB".toByteArray().copyInto(p, h); p[h+4]=1; p[h+5]=0xbd.toByte(); p[h+6]=35; p[h+8]=10; p[h+12]=83
        "Index song".toByteArray().copyInto(p, h+16); "Artist".toByteArray().copyInto(p, h+48)
        b.putInt(at+88, 0xac6e25e9.toInt()).putInt(at+92, 0x40bbea0d)
        return seal(p)
    }
    @Test fun sparseIndexAndUnknownSize() {
        val entries = MusicIndex.decode(fixture())
        assertEquals(255, entries.size)
        assertEquals(MusicIndex.State.UNKNOWN, entries[0].state)
        assertEquals("Index song", entries[200].track!!.title)
        assertNull(entries[200].size)
        assertFalse(entries[200].track!!.complete)
        assertEquals(MusicPlaylists.Entry(200, 0xac6e25e9.toInt(), 0x40bbea0d), entries[200].fingerprint)
    }
    @Test fun freshIndexBecomesTheBandListing() {
        val token = ByteArray(8) { (it + 1).toByte() }
        val snap = MusicIndex.decodeSnapshot(fresh(token, tombstones = listOf(4), short = listOf(2)))
        val slots = MusicIndex.toSlots(snap)
        assertEquals(201, slots.size)                     // up to the last slot with a file; the never-written slots after it are dropped
        slots.forEachIndexed { i, s -> assertEquals(i, s.slot) }
        val song = slots[200]
        assertEquals(MusicBand.State.TRACK, song.state)
        assertEquals("Index song", song.track!!.title); assertEquals("Artist", song.track!!.artist)
        assertEquals(0L, song.fileBytes)                  // size unknown in this fixture
        assertEquals(MusicPlaylists.Entry(200, 0xac6e25e9.toInt(), 0x40bbea0d), song.fingerprint)
        assertEquals(MusicBand.State.EMPTY, slots[4].state); assertEquals(8L, slots[4].fileBytes)     // the cleared marker
        assertEquals(MusicBand.State.UNPLAYABLE, slots[2].state)
        assertEquals(MusicBand.State.EMPTY, slots[0].state); assertEquals(0L, slots[0].fileBytes)    // could not be opened: no file as far as the list goes
    }
    @Test fun anIndexWithNoFilesIsAnEmptyListing() {
        val token = ByteArray(8) { (it + 1).toByte() }
        val data = fresh(token, emptyList())
        data[MusicIndex.HEADER + 200 * MusicIndex.RECORD] = MusicIndex.State.UNKNOWN.ordinal.toByte()
        (8 until MusicIndex.RECORD).forEach { data[MusicIndex.HEADER + 200 * MusicIndex.RECORD + it] = 0 }
        data[MusicIndex.HEADER + 200 * MusicIndex.RECORD + 1] = 0
        ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).putInt(MusicIndex.HEADER + 200 * MusicIndex.RECORD + 4, -1)
        assertEquals(emptyList<MusicBand.Slot>(), MusicIndex.toSlots(MusicIndex.decodeSnapshot(seal(data))))
    }
    @Test fun scanRequestCorrelationDoesNotTreatZeroOrLegacyAsFresh() {
        val token = ByteArray(8) { (it + 1).toByte() }
        assertFalse(MusicIndex.decodeSnapshot(fixture()).matches(token))
        val current = fixture().also { it[4] = 2; token.copyInto(it, 8) }
        assertTrue(MusicIndex.decodeSnapshot(seal(current)).matches(token))
        assertFalse(MusicIndex.decodeSnapshot(current).matches(ByteArray(8)))
        assertFalse(MusicIndex.decodeSnapshot(current).matches(ByteArray(8) { 1 }))
        val invalidLegacy = fixture().also { token.copyInto(it, 8) }
        assertThrows(IllegalArgumentException::class.java) { MusicIndex.decodeSnapshot(seal(invalidLegacy)) }
        current[8] = 99
        assertThrows(IllegalArgumentException::class.java) { MusicIndex.decodeSnapshot(current) }
    }
    private fun fresh(token: ByteArray, tombstones: List<Int>, short: List<Int> = emptyList()): ByteArray {
        val data = fixture(); data[4] = 2; token.copyInto(data, 8)
        for (s in tombstones) { val at = MusicIndex.HEADER + s * MusicIndex.RECORD; data[at] = MusicIndex.State.TOMBSTONE.ordinal.toByte(); ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).putInt(at + 4, 8) }
        for (s in short) data[MusicIndex.HEADER + s * MusicIndex.RECORD] = MusicIndex.State.SHORT.ordinal.toByte()
        return seal(data)
    }
    @Test fun freshPlanTakesMarkersThenNeverWrittenSlots() {
        val token = ByteArray(8) { (it + 1).toByte() }
        val snap = MusicIndex.decodeSnapshot(fresh(token, tombstones = listOf(4, 9), short = listOf(2)))
        val two = MusicIndex.planFromFresh(snap, 2)!!
        assertEquals(listOf(4, 9), two.slots); assertEquals(setOf(4, 9), two.exact)
        val four = MusicIndex.planFromFresh(snap, 4)!!
        assertEquals(listOf(4, 9, 0, 1), four.slots)       // never-written (unknown) slots follow; the SHORT slot 2 is skipped
        assertEquals(setOf(4, 9), four.exact)
        assertEquals(252, MusicIndex.planFromFresh(snap, 252)!!.slots.size)   // 255 - slot 200 (song) - slot 2 (short) - 1 more tombstone counted once
        assertNull(MusicIndex.planFromFresh(snap, 254))
    }
    @Test fun planningFromTheListingEqualsPlanningFromTheIndex() {
        val snap = MusicIndex.decodeSnapshot(fresh(ByteArray(8) { (it + 1).toByte() }, tombstones = listOf(4, 9), short = listOf(2)))
        val slots = MusicIndex.toSlots(snap)                // what the cache keeps
        for (n in 1..MusicTransfer.SLOTS) {
            val a = MusicIndex.planFromFresh(snap, n); val b = MusicBandCache.plan(slots, n)
            assertEquals(a?.slots, b?.slots); assertEquals(a?.exact, b?.exact)
        }
    }
    @Test fun awaitFreshWaitsForTheMatchingToken() {
        val token = ByteArray(8) { (it + 1).toByte() }
        val old = fresh(ByteArray(8) { 9 }, listOf(1)); val current = fresh(token, listOf(1))
        var clock = 0L; var reads = 0; val logs = ArrayList<String>()
        val snap = MusicIndex.awaitFresh(token, 45_000, { clock += it }, log = { logs += it }, now = { clock }) { reads++; if (reads < 3) old else current }
        assertNotNull(snap); assertEquals(3, reads); assertTrue(logs.single().contains("3 read(s)"))
    }
    @Test fun awaitFreshGivesUpAndIgnoresUnreadableFiles() {
        val token = ByteArray(8) { 5 }
        var clock = 0L; var reads = 0
        assertNull(MusicIndex.awaitFresh(token, 6_000, { clock += it }, now = { clock }) { reads++; if (reads == 1) null else byteArrayOf(1, 2) })
        assertTrue(reads in 3..4)
        assertThrows(java.util.concurrent.CancellationException::class.java) { MusicIndex.awaitFresh(token, 6_000, { }, cancelled = { true }) { null } }
    }
    @Test fun rejectsCorruptionVersionAndInvalidState() {
        val p = fixture()
        assertThrows(IllegalArgumentException::class.java) { MusicIndex.decode(p.copyOf(p.size-1)) }
        p[100] = 1; assertThrows(IllegalArgumentException::class.java) { MusicIndex.decode(p) }
        val version = fixture().also { it[4] = 3 }; assertThrows(IllegalArgumentException::class.java) { MusicIndex.decode(seal(version)) }
        val state = fixture().also { it[MusicIndex.HEADER] = 3; it[MusicIndex.HEADER+1] = 1 }; assertThrows(IllegalArgumentException::class.java) { MusicIndex.decode(seal(state)) }
    }
}
