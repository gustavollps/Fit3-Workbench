package dev.fit3.home

import dev.fit3.home.map.MapFile
import org.junit.Assert.*
import org.junit.Test

class SyntheticMapTest {
    @Test fun generatesValidFullSizeMapAndReplacesOnlySlotZero() {
        val map = SyntheticMap.bytes()
        assertEquals(512 * 1024, map.size)
        assertEquals("f93e3d90ab68cf9c3837392d239e41bd0c0a5d94e778bd07340ef32d8559115d", BandInstall.sha256(map))
        val decoded = MapFile.decode(map)
        assertEquals(514, decoded.roadCount)
        assertEquals(0, decoded.routePointCount)
        val old = listOf(MapSlots.Entry(1, 100, 2, "Old"), MapSlots.Entry(3, 200, 4, "Keep"), null, null)
        val band = MockBand(mutableMapOf(MapSlots.GUARD_PATH to MapSlots.GUARD, MapSlots.PATH to MapSlots.encode(old)))
        SyntheticMap.send(BandFiles(band.input, band.output) { })
        assertArrayEquals(map, band.files[MapSlots.maps[0]])
        val updated = MapSlots.decode(band.files[MapSlots.PATH]!!)
        assertEquals(old[1], updated[1])
        assertEquals(MapSlots.crc(map), updated[0]!!.crc)
        assertEquals(map.size, updated[0]!!.size)
        assertNull(band.files[MapSlots.maps[1]])
    }

    @Test fun missingGuardFailsBeforeChangingFiles() {
        val band = MockBand()
        assertThrows(BandFiles.BandException::class.java) { SyntheticMap.send(BandFiles(band.input, band.output) { }) }
        assertTrue(band.files.isEmpty())
    }
}
