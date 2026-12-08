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
                if (String(part, Charsets.ISO_8859_1).startsWith("33bin,/user/map3.bin,")) throw java.io.IOException("link lost")
                band.output.write(part)
            }
        }
        val files = BandFiles(band.input, output) { }
        val progress = ArrayList<Int>()
        assertThrows(java.io.IOException::class.java) { MapSend.replaceSlot(files, original, 2, ByteArray(100), ByteArray(464), "New", progress = { progress += it }) }
        assertTrue(progress.isNotEmpty()); assertTrue(progress.all { it < 100 })
        assertEquals(listOf(original[0], null, null, null), MapSlots.decode(band.files[MapSlots.PATH]!!))
    }
    @Test fun emptyStorageGetsAnEmptyVerifiedIndexAndGuard() {
        val band = MockBand(); val files = BandFiles(band.input, band.output) { }
        val result = MapSend.index(files, initialized = false)
        assertEquals(List<MapSlots.Entry?>(4) { null }, result)
        assertEquals(result, MapSlots.decode(band.files[MapSlots.PATH]!!))
        assertArrayEquals(MapSlots.GUARD, band.files[MapSlots.GUARD_PATH])
    }
    @Test fun missingIndexWithAnySlotPayloadIsRefusedWithoutWrites() {
        for (path in MapSlots.maps + MapSlots.refs) {
            val payload = byteArrayOf(1, 2, 3)
            val band = MockBand(mutableMapOf(path to payload))
            val files = BandFiles(band.input, band.output) { }
            assertThrows(BandFiles.BandException::class.java) { MapSend.index(files, initialized = false) }
            assertEquals(setOf(path), band.files.keys)
            assertArrayEquals(payload, band.files[path])
            assertTrue(band.log.none { it.startsWith("33bin,") })
        }
    }
    @Test fun missingObservedIndexOrGuardedStorageIsNeverReinitialized() {
        for (guard in listOf(false, true)) {
            val band = MockBand(if (guard) mutableMapOf(MapSlots.GUARD_PATH to MapSlots.GUARD) else mutableMapOf())
            val before = band.files.toMap()
            assertThrows(BandFiles.BandException::class.java) {
                MapSend.index(BandFiles(band.input, band.output) { }, initialized = !guard)
            }
            assertEquals(before.keys, band.files.keys)
            assertTrue(band.log.none { it.startsWith("33bin,") })
        }
    }
    @Test fun malformedIndexIsNeverOverwritten() {
        val raw = byteArrayOf(1, 2, 3)
        val band = MockBand(mutableMapOf(MapSlots.PATH to raw))
        assertThrows(BandFiles.BandException::class.java) {
            MapSend.index(BandFiles(band.input, band.output) { }, initialized = false)
        }
        assertArrayEquals(raw, band.files[MapSlots.PATH])
        assertTrue(band.log.none { it.startsWith("33bin,") })
    }
    @Test fun persistentGuardIsWrittenAndChecked() {
        val band = MockBand(); val files = BandFiles(band.input, band.output) { }
        MapSend.ensureGuard(files)
        assertArrayEquals(MapSlots.GUARD, band.files[MapSlots.GUARD_PATH])
        band.files[MapSlots.GUARD_PATH] = "BAD!".toByteArray()
        assertThrows(BandFiles.BandException::class.java) { MapSend.ensureGuard(files) }
        assertArrayEquals("BAD!".toByteArray(), band.files[MapSlots.GUARD_PATH])
    }
}
