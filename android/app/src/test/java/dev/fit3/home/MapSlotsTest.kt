package dev.fit3.home

import java.nio.ByteBuffer
import java.nio.ByteOrder
import org.junit.Assert.*
import org.junit.Test

class MapSlotsTest {
    @Test fun indexRoundTripAndMalformedIndexFailsClosed() {
        val slots = listOf(MapSlots.Entry(0xfeedbeefL, 42, 23, "Home"), null, MapSlots.Entry(0, 96000, 0, "Walk"), null)
        val encoded = MapSlots.encode(slots)
        assertEquals(148, encoded.size)
        assertEquals(slots, MapSlots.decode(encoded))
        assertThrows(IllegalArgumentException::class.java) { MapSlots.decode(encoded.copyOf(147)) }
        assertThrows(IllegalArgumentException::class.java) { MapSlots.decode(encoded.copyOf().also { it[4 + 36] = 1 }) }
        assertThrows(IllegalArgumentException::class.java) { MapSlots.decode(encoded.copyOf().also { it[4 + 12] = 1 }) }
    }
    @Test fun activeRecordRequiresCorrectMagicAndValidSlot() {
        fun record(slot: Int) = ByteBuffer.allocate(12).order(ByteOrder.LITTLE_ENDIAN).put("MAS1".toByteArray()).putInt(slot).putInt(-1).array()
        assertEquals(MapSlots.Active(3, 0xffffffffL), MapSlots.active(record(3)))
        assertNull(MapSlots.active(record(-1)))
        assertNull(MapSlots.active(record(4)))
        assertNull(MapSlots.active(record(1).also { it[0] = 0 }))
    }
    @Test fun writesAndReadsBackSelectedSlotOnly() {
        val band = MockBand(); val files = BandFiles(band.input, band.output) { }
        val map = ByteArray(100) { it.toByte() }; val pins = ByteArray(464) { (it * 3).toByte() }
        MapSend.writeSlot(files, 2, map, pins)
        assertArrayEquals(map, band.files[MapSlots.maps[2]])
        assertArrayEquals(pins, band.files[MapSlots.refs[2]])
        assertNull(band.files[MapSlots.maps[0]])
    }
    @Test fun replacementReportsMonotonicProgressUntilPublicationIsVerified() {
        val band = MockBand(); val seen = ArrayList<Int>()
        val files = BandFiles(band.input, band.output) { }
        MapSend.replaceSlot(files, listOf(null, null, null, null), 0, ByteArray(100), ByteArray(464), "Map", progress = { seen += it })
        assertEquals(0, seen.first()); assertEquals(100, seen.last())
        assertTrue(seen.dropLast(1).all { it < 100 })
        assertTrue(seen.zipWithNext().all { (a, b) -> a <= b })
        assertNotNull(MapSlots.decode(band.files[MapSlots.PATH]!!)[0])
    }
    @Test fun settingsWriteReportsMonotonicProgress() {
        val band = MockBand(); val seen = ArrayList<Int>()
        MapSend.writeCfg(BandFiles(band.input, band.output) { }, dev.fit3.home.map.MapCfg(30)) { seen += it }
        assertTrue(seen.isNotEmpty() && seen.all { it in 0..99 })
        assertTrue(seen.zipWithNext().all { (a, b) -> a <= b })
    }
    @Test fun interruptedReplacementLeavesOnlyTargetSlotUnavailable() {
        val original = listOf(MapSlots.Entry(1, 30, 2, "One"), null, MapSlots.Entry(3, 40, 4, "Three"), null)
        val band = MockBand()
        val output = object : java.io.OutputStream() {
            override fun write(b: Int) = band.output.write(b)
            override fun write(b: ByteArray, off: Int, len: Int) {
                val part = b.copyOfRange(off, off + len)
                if (Regex("^\\d+bin,${Regex.escape(MapSlots.maps[2])},").containsMatchIn(String(part, Charsets.ISO_8859_1))) throw java.io.IOException("link lost")
                band.output.write(part)
            }
        }
        val files = BandFiles(band.input, output) { }
        val progress = ArrayList<Int>()
        assertThrows(java.io.IOException::class.java) { MapSend.replaceSlot(files, original, 2, ByteArray(100), ByteArray(464), "New", progress = { progress += it }) }
        assertTrue(progress.isNotEmpty()); assertTrue(progress.all { it < 100 })
        assertEquals(listOf(original[0], null, null, null), MapSlots.decode(band.files[MapSlots.PATH]!!))
    }
    @Test fun pendingMigrationCanResumeOnlyIfEveryPayloadStillMatches() {
        val map = ByteArray(40) { it.toByte() }; val pins = ByteArray(464) { (it * 7).toByte() }
        val pending = listOf(MapSlots.Entry(MapSlots.crc(map), map.size, MapSlots.crc(pins), "Map"), null, null, null)
        val maps = listOf(map, null, null, null); val refs = listOf(pins, null, null, null)
        assertTrue(MapSlots.matchesPending(pending, maps, refs))
        assertFalse(MapSlots.matchesPending(pending, listOf(map.copyOf().also { it[1] = 99 }, null, null, null), refs))
        assertFalse(MapSlots.matchesPending(pending, maps, listOf(pins, byteArrayOf(1), null, null)))
        assertFalse(MapSlots.matchesPending(pending, maps, listOf(null, null, null, null)))
    }
    @Test fun persistentGuardIsWrittenAndChecked() {
        val band = MockBand(); val files = BandFiles(band.input, band.output) { }
        MapSend.ensureGuard(files)
        assertArrayEquals(MapSlots.GUARD, band.files[MapSlots.GUARD_PATH])
        band.files[MapSlots.GUARD_PATH] = "BAD!".toByteArray()
        assertThrows(BandFiles.BandException::class.java) { MapSend.ensureGuard(files) }
        assertArrayEquals("BAD!".toByteArray(), band.files[MapSlots.GUARD_PATH])
    }
    @Test fun forcedRebuildKeepsValidSlotsDropsBrokenOnesAndWritesGuard() {
        val band = MockBand(); val files = BandFiles(band.input, band.output) { }
        val map = SyntheticMap.bytes(); val pins = ByteArray(464)
        band.files[MapSlots.maps[1]] = map; band.files[MapSlots.refs[1]] = pins
        band.files[MapSlots.maps[2]] = ByteArray(50) { 7 }; band.files[MapSlots.refs[2]] = pins // not a map
        val entries = MapSend.rebuildIndex(files)
        assertEquals(listOf(null, "Map 2", null, null), entries.map { it?.name })
        assertEquals(entries, MapSlots.decode(band.files[MapSlots.PATH]!!))
        assertArrayEquals(MapSlots.GUARD, band.files[MapSlots.GUARD_PATH])
        assertArrayEquals(map, band.files[MapSlots.maps[1]]) // nothing deleted or rewritten
    }
}
