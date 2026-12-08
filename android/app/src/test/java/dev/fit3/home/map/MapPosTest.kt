package dev.fit3.home.map

import org.junit.Assert.*
import org.junit.Test

class MapPosTest {
    @Test fun layoutIsExactlyTheWireFormat() {
        val b = MapPos(0x01020304, -3, 1000, 42, 12345, mapCrc = 0xAABBCCDDL).encode()
        assertEquals(28, b.size)
        assertEquals("POS3", String(b, 0, 4, Charsets.ISO_8859_1))
        assertArrayEquals(byteArrayOf(4, 3, 2, 1), b.copyOfRange(4, 8))
        assertArrayEquals(byteArrayOf(-3, -1, -1, -1), b.copyOfRange(8, 12))
        assertArrayEquals(byteArrayOf(0xE8.toByte(), 3, 0, 0), b.copyOfRange(12, 16))
        assertArrayEquals(byteArrayOf(42, 0, 0, 0), b.copyOfRange(16, 20))
        assertArrayEquals(byteArrayOf(0x39, 0x30, 0, 0), b.copyOfRange(20, 24))
        assertArrayEquals(byteArrayOf(0xdd.toByte(), 0xcc.toByte(), 0xbb.toByte(), 0xaa.toByte()), b.copyOfRange(24, 28))
    }
    @Test fun unknownMarkers() {
        val b = MapPos(1, 0, 0, null, null, mapCrc = 0xAABBCCDDL).encode()
        assertArrayEquals(byteArrayOf(-1, -1, 0, 0), b.copyOfRange(16, 20))
        assertArrayEquals(byteArrayOf(-1, -1, -1, -1), b.copyOfRange(20, 24))
        assertEquals(MapPos(1, 0, 0, null, null, mapCrc = 0xAABBCCDDL), MapPos.decode(b))
    }
    @Test fun roundTripAndSequenceWrap() {
        val p = MapPos(-1, -2_000_000, 2_000_000, 100, 0xFFFFFFFEL, mapCrc = 0xAABBCCDDL)   // seq -1 = u32 0xFFFFFFFF
        assertEquals(p, MapPos.decode(p.encode()))
        assertArrayEquals(byteArrayOf(-1, -1, -1, -1), p.encode().copyOfRange(4, 8))
    }
    @Test fun decodeRejectsShortOrWrongMagic() {
        assertNull(MapPos.decode(ByteArray(0)))
        assertNull(MapPos.decode(ByteArray(16)))
        val record = MapPos(1, 0, 0, 0, 0, mapCrc = 1).encode()
        assertNull(MapPos.decode(record.copyOf(24).also { it[3] = '2'.code.toByte() }))
        assertNull(MapPos.decode(record + byteArrayOf(0)))
        assertNull(MapPos.decode(MapPos(1, 0, 0, 0, 0, mapCrc = 0xAABBCCDDL).encode().also { it[0] = 'X'.code.toByte() }))
    }
    @Test fun accuracyRoundTripsAndZeroMeansUnknown() {
        val p = MapPos(1, 0, 0, null, null, 1500, mapCrc = 0xAABBCCDDL)
        assertArrayEquals(byteArrayOf(0xdc.toByte(), 5), p.encode().copyOfRange(18, 20))
        assertEquals(p, MapPos.decode(p.encode()))
        assertNull(MapPos.decode(MapPos(1, 0, 0, 0, 0, mapCrc = 0xAABBCCDDL).encode())!!.accuracyM)
        assertThrows(IllegalArgumentException::class.java) { p.copy(accuracyM = 0).encode() }
        assertThrows(IllegalArgumentException::class.java) { p.copy(accuracyM = 65536).encode() }
    }
    @Test fun rejectsOutOfRange() {
        val p = MapPos(1, 0, 0, 0, 0, mapCrc = 1)
        assertThrows(IllegalArgumentException::class.java) { p.copy(mapCrc = -1).encode() }
        assertThrows(IllegalArgumentException::class.java) { p.copy(mapCrc = 0x100000000L).encode() }
        assertThrows(IllegalArgumentException::class.java) { MapPos(1, 0, 0, 101, 0, mapCrc = 0xAABBCCDDL).encode() }
        assertThrows(IllegalArgumentException::class.java) { MapPos(1, 0, 0, 0, 0xFFFFFFFFL, mapCrc = 0xAABBCCDDL).encode() }
    }
}
