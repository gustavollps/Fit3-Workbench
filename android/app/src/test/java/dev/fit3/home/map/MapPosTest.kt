package dev.fit3.home.map

import org.junit.Assert.*
import org.junit.Test

class MapPosTest {
    @Test fun layoutIsExactlyTheWireFormat() {
        val b = MapPos(0x01020304, -3, 1000, 42, 12345).encode()
        assertEquals(24, b.size)
        assertEquals("POS2", String(b, 0, 4, Charsets.ISO_8859_1))
        assertArrayEquals(byteArrayOf(4, 3, 2, 1), b.copyOfRange(4, 8))
        assertArrayEquals(byteArrayOf(-3, -1, -1, -1), b.copyOfRange(8, 12))
        assertArrayEquals(byteArrayOf(0xE8.toByte(), 3, 0, 0), b.copyOfRange(12, 16))
        assertArrayEquals(byteArrayOf(42, 0, 0, 0), b.copyOfRange(16, 20))
        assertArrayEquals(byteArrayOf(0x39, 0x30, 0, 0), b.copyOfRange(20, 24))
    }
    @Test fun unknownMarkers() {
        val b = MapPos(1, 0, 0, null, null).encode()
        assertArrayEquals(byteArrayOf(-1, -1, 0, 0), b.copyOfRange(16, 20))
        assertArrayEquals(byteArrayOf(-1, -1, -1, -1), b.copyOfRange(20, 24))
        assertEquals(MapPos(1, 0, 0, null, null), MapPos.decode(b))
    }
    @Test fun roundTripAndSequenceWrap() {
        val p = MapPos(-1, -2_000_000, 2_000_000, 100, 0xFFFFFFFEL)   // seq -1 = u32 0xFFFFFFFF
        assertEquals(p, MapPos.decode(p.encode()))
        assertArrayEquals(byteArrayOf(-1, -1, -1, -1), p.encode().copyOfRange(4, 8))
    }
    @Test fun decodeRejectsShortOrWrongMagic() {
        assertNull(MapPos.decode(ByteArray(0)))
        assertNull(MapPos.decode(ByteArray(16)))
        assertNull(MapPos.decode(MapPos(1, 0, 0, 0, 0).encode().also { it[0] = 'X'.code.toByte() }))
    }
    @Test fun accuracyUsesReservedWordAndLegacyRecordsRemainUnknown() {
        val p = MapPos(1, 0, 0, null, null, 1500)
        assertArrayEquals(byteArrayOf(0xdc.toByte(), 5), p.encode().copyOfRange(18, 20))
        assertEquals(p, MapPos.decode(p.encode()))
        assertNull(MapPos.decode(MapPos(1, 0, 0, 0, 0).encode())!!.accuracyM)
        assertThrows(IllegalArgumentException::class.java) { p.copy(accuracyM = 0).encode() }
        assertThrows(IllegalArgumentException::class.java) { p.copy(accuracyM = 65536).encode() }
    }
    @Test fun rejectsOutOfRange() {
        assertThrows(IllegalArgumentException::class.java) { MapPos(1, 0, 0, 101, 0).encode() }
        assertThrows(IllegalArgumentException::class.java) { MapPos(1, 0, 0, 0, 0xFFFFFFFFL).encode() }
    }
}
