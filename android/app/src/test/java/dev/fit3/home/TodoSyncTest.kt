package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

class TodoSyncTest {
    class Source(var lists: List<SourceList>, var failMark: Boolean = false) : TodoSource {
        val marked = ArrayList<String>()
        val reopened = ArrayList<String>()
        override fun snapshot() = lists
        override fun setDone(ids: List<String>, done: Boolean): Int {
            if (failMark) throw SourceException("Unlock the phone, then sync again.")
            if (done) marked += ids else reopened += ids
            lists = lists.map { l -> l.copy(done = l.ids.indices.map { if (l.ids[it] in ids) done else l.done[it] }) }
            return ids.size
        }
    }
    class Mem(var state: SyncState? = null) : SyncStateStore {
        var next: PendingSync? = null
        override fun load() = state
        override fun pending() = next
        override fun prepare(pending: PendingSync) { next = pending }
        override fun promote() { state = next!!.state; next = null }
        override fun discardPending() { next = null }
    }
    private val lists = listOf(SourceList("Compras", listOf("a", "b", "c"), listOf("Leite", "Pão", "Café")), SourceList("Trabalho", listOf("d"), listOf("João")))
    private fun marks(snapshot: Long, n: Int, ticked: Set<Int>, baseline: Set<Int> = emptySet()): ByteArray {
        val nb = (n + 7) / 8; val b = ByteBuffer.allocate(12 + 2 * nb + 4).order(ByteOrder.LITTLE_ENDIAN)
        b.put("TDM1".toByteArray()).putInt(snapshot.toInt()).putShort(n.toShort()).putShort(0)
        val bits = ByteArray(nb).also { for (i in ticked) it[i / 8] = (it[i / 8].toInt() or (1 shl (i % 8))).toByte() }
        val changed = ByteArray(nb).also { for (i in 0 until n) if ((i in ticked) != (i in baseline)) it[i / 8] = (it[i / 8].toInt() or (1 shl (i % 8))).toByte() }
        b.put(bits).put(changed); val crc = CRC32().apply { update(b.array(), 0, b.position()) }.value; b.putInt(crc.toInt()); return b.array()
    }

    @Test fun interruptedTransferRecoversCompletedFileBeforeApplyingMarks() {
        val band = MockBand(); val mem = Mem(); val src = Source(lists)
        val files = BandFiles(band.input, band.output) { }
        TodoSync.run(files, src, mem, 1000)
        val state = SyncState(2000, listOf("d", "a"), listOf(false, false))
        val data = TodoFile.encode(2000, listOf(TodoList("New", listOf(false to "D", false to "A"))))
        mem.prepare(PendingSync.forFile(state, data)); band.files[TodoFile.DAT_PATH] = data
        band.files[TodoFile.SAV_PATH] = marks(2000, 2, setOf(0))
        TodoSync.run(files, src, mem, 3000)
        assertEquals(listOf("d"), src.marked)
        assertNull(mem.next)
    }
    @Test fun interruptedIncompleteTransferKeepsPriorMapping() {
        val band = MockBand(); val mem = Mem(); val src = Source(lists)
        val files = BandFiles(band.input, band.output) { }
        TodoSync.run(files, src, mem, 1000)
        mem.prepare(PendingSync.forFile(SyncState(2000, listOf("d")), byteArrayOf(1, 2, 3)))
        band.files[TodoFile.DAT_PATH] = byteArrayOf(1, 2)
        band.files[TodoFile.SAV_PATH] = marks(1000, 4, setOf(1))
        TodoSync.run(files, src, mem, 3000)
        assertEquals(listOf("b"), src.marked)
        assertNull(mem.next)
    }
    @Test fun firstSyncWritesTheFoldedSnapshotAndRemembersIds() {
        val band = MockBand(); val mem = Mem()
        val r = TodoSync.run(BandFiles(band.input, band.output) { }, Source(lists), mem, 1000)
        assertEquals(4, r.items); assertEquals(2, r.lists); assertEquals(0, r.marksApplied)
        assertEquals(SyncState(1000, listOf("a", "b", "c", "d")), mem.state)
        val dat = String(band.files[TodoFile.DAT_PATH]!!, Charsets.ISO_8859_1)
        assertTrue(dat.contains("Pao") && dat.contains("Joao") && !dat.contains("ã"))
    }
    @Test fun syncReportsMonotonicProgressBelowOneHundred() {
        val band = MockBand(); val seen = ArrayList<Int>()
        TodoSync.run(BandFiles(band.input, band.output) { }, Source(lists), Mem(), 1000) { seen += it }
        assertTrue(seen.isNotEmpty() && seen.all { it in 0..99 })
        assertTrue(seen.zipWithNext().all { (a, b) -> a <= b })
    }
    @Test fun bandMarksAreAppliedBeforeTheNewSnapshot() {
        val band = MockBand(); val mem = Mem(); val src = Source(lists)
        TodoSync.run(BandFiles(band.input, band.output) { }, src, mem, 1000)
        band.files[TodoFile.SAV_PATH] = marks(1000, 4, setOf(1, 3))      // Pão and João ticked on the band
        val r = TodoSync.run(BandFiles(band.input, band.output) { }, src, mem, 2000)
        assertEquals(listOf("b", "d"), src.marked); assertEquals(2, r.marksApplied)
        assertEquals(SyncState(2000, listOf("a", "b", "c", "d"), listOf(false, true, false, true)), mem.state)
        assertEquals(2, r.lists)
    }
    @Test fun staleOrDamagedMarksAreIgnored() {
        val band = MockBand(); val mem = Mem(); val src = Source(lists)
        TodoSync.run(BandFiles(band.input, band.output) { }, src, mem, 1000)
        band.files[TodoFile.SAV_PATH] = marks(999, 4, setOf(0))
        assertEquals(0, TodoSync.run(BandFiles(band.input, band.output) { }, src, mem, 2000).marksApplied)
        band.files[TodoFile.SAV_PATH] = marks(2000, 4, setOf(0)).also { it[13] = (it[13].toInt() xor 1).toByte() }
        assertEquals(0, TodoSync.run(BandFiles(band.input, band.output) { }, src, mem, 3000).marksApplied)
        assertTrue(src.marked.isEmpty())
    }
    @Test fun aLockedPhoneAbortsBeforeTheBandFileChanges() {
        val band = MockBand(); val mem = Mem(); val src = Source(lists)
        TodoSync.run(BandFiles(band.input, band.output) { }, src, mem, 1000)
        val before = band.files[TodoFile.DAT_PATH]!!.copyOf()
        band.files[TodoFile.SAV_PATH] = marks(1000, 4, setOf(0)); src.failMark = true
        assertThrows(SourceException::class.java) { TodoSync.run(BandFiles(band.input, band.output) { }, src, mem, 2000) }
        assertArrayEquals(before, band.files[TodoFile.DAT_PATH]); assertEquals(1000L, mem.state!!.snapshot)
    }
    @Test fun snapshotIdAlwaysChanges() {
        val band = MockBand(); val mem = Mem()
        TodoSync.run(BandFiles(band.input, band.output) { }, Source(lists), mem, 1000)
        TodoSync.run(BandFiles(band.input, band.output) { }, Source(lists), mem, 1000)
        assertEquals(1001L, mem.state!!.snapshot)
    }
    @Test fun limitsKeepIdsParallel() {
        val big = List(10) { l -> SourceList("L$l", List(300) { "i$l-$it" }, List(300) { "t" }) }
        val band = MockBand(); val mem = Mem()
        val r = TodoSync.run(BandFiles(band.input, band.output) { }, Source(big), mem, 1)
        assertEquals(600, r.items); assertEquals(600, mem.state!!.ids.size); assertEquals(8, r.lists)
        val expected = big.take(8).mapIndexed { index, list ->
            val n = when (index) { 0, 1, 2 -> 200; else -> 0 }
            TodoList(list.name, List(n) { false to "t" })
        }
        assertArrayEquals(TodoFile.encode(1, expected), band.files[TodoFile.DAT_PATH])
    }
    @Test fun emptyListsKeepTheirPlaceAndMarksStillMapToTheRightItem() {
        val band = MockBand(); val mem = Mem()
        val src = Source(listOf(
            SourceList("Work", emptyList(), emptyList()),
            SourceList("General", listOf("g1", "g2"), listOf("First", "Second")),
            SourceList("Groceries", emptyList(), emptyList()),
            SourceList("Other", listOf("o1"), listOf("Last"))
        ))
        val files = BandFiles(band.input, band.output) { }
        val report = TodoSync.run(files, src, mem, 1000)
        assertEquals(4, report.lists); assertEquals(3, report.items)
        assertArrayEquals(TodoFile.encode(1000, listOf(
            TodoList("Work", emptyList()),
            TodoList("General", listOf(false to "First", false to "Second")),
            TodoList("Groceries", emptyList()),
            TodoList("Other", listOf(false to "Last"))
        )), band.files[TodoFile.DAT_PATH])
        assertEquals(listOf("g1", "g2", "o1"), mem.state!!.ids)
        band.files[TodoFile.SAV_PATH] = marks(1000, 3, setOf(1, 2))
        val next = TodoSync.run(files, src, mem, 2000)
        assertEquals(listOf("g2", "o1"), src.marked)
        assertEquals(4, next.lists); assertEquals(listOf("g1", "g2", "o1"), mem.state!!.ids)
        assertArrayEquals(TodoFile.encode(2000, listOf(
            TodoList("Work", emptyList()), TodoList("General", listOf(false to "First", true to "Second")),
            TodoList("Groceries", emptyList()), TodoList("Other", listOf(true to "Last"))
        )), band.files[TodoFile.DAT_PATH])
    }
    @Test fun mixedBaselineSupportsReopeningAndCompletingInTheSameSync() {
        val band = MockBand(); val mem = Mem()
        val src = Source(listOf(SourceList("Work", listOf("a", "b", "c"), listOf("Open", "Done", "Untouched"), listOf(false, true, true))))
        val files = BandFiles(band.input, band.output) { }
        TodoSync.run(files, src, mem, 1000)
        assertArrayEquals(TodoFile.encode(1000, listOf(TodoList("Work", listOf(false to "Open", true to "Done", true to "Untouched")))), band.files[TodoFile.DAT_PATH])
        band.files[TodoFile.SAV_PATH] = marks(1000, 3, setOf(0, 2), setOf(1, 2))
        val report = TodoSync.run(files, src, mem, 2000)
        assertEquals(listOf("a"), src.marked); assertEquals(listOf("b"), src.reopened)
        assertEquals(2, report.marksApplied)
        assertEquals(SyncState(2000, listOf("a", "b", "c"), listOf(true, false, true)), mem.state)
    }
    @Test fun unchangedBandStateDoesNotOverwriteAPhoneChange() {
        val band = MockBand(); val mem = Mem()
        val src = Source(listOf(SourceList("Work", listOf("a"), listOf("Task"), listOf(true))))
        val files = BandFiles(band.input, band.output) { }
        TodoSync.run(files, src, mem, 1000)
        src.lists = listOf(SourceList("Work", listOf("a"), listOf("Task"), listOf(false)))
        band.files[TodoFile.SAV_PATH] = marks(1000, 1, setOf(0), setOf(0))
        assertEquals(0, TodoSync.run(files, src, mem, 2000).marksApplied)
        assertTrue(src.marked.isEmpty()); assertTrue(src.reopened.isEmpty())
        assertEquals(listOf(false), mem.state!!.done)
    }
    @Test fun snapshotKeepsTrueTotalsWhenOnlySomeItemsFit() {
        val band = MockBand(); val mem = Mem()
        val src = Source(listOf(SourceList("Work", listOf("a", "b"), listOf("A", "B"), listOf(false, true), 30, 4)))
        TodoSync.run(BandFiles(band.input, band.output) { }, src, mem, 0x01020304)
        val golden = "54444f3204030201010002000000000004576f726b021e000400000141010142b03b747e"
        val bytes = ByteArray(golden.length / 2) { golden.substring(it * 2, it * 2 + 2).toInt(16).toByte() }
        assertArrayEquals(bytes, band.files[TodoFile.DAT_PATH])
    }
}
