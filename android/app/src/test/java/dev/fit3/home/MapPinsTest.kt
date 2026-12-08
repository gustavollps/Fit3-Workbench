package dev.fit3.home

import dev.fit3.home.map.DecodedMap
import org.junit.Assert.*
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

class MapPinsTest {
    private val map = DecodedMap(0, 2, 100, -123456789, 987654321, emptyList(), listOf(intArrayOf(0, 0), intArrayOf(1, 1)))

    @Test fun encodingIsFixedSizeAndPreservesSignedCoordinatesAndLabels() {
        val bytes = MapPins.encode(map, listOf(MapPin(-32768, 32767, "Home"), MapPin(4, -5, "abcdefghijklmnopqrst")))
        assertEquals(464, bytes.size)
        val b = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        val magic = ByteArray(4); b.get(magic)
        assertEquals("REF1", String(magic, Charsets.US_ASCII))
        assertEquals(map.originLatE7, b.int); assertEquals(map.originLonE7, b.int); assertEquals(2, b.int)
        assertEquals(-32768, b.int); assertEquals(32767, b.int)
        val label = ByteArray(20); b.get(label); assertEquals("Home", String(label.takeWhile { it != 0.toByte() }.toByteArray(), Charsets.US_ASCII))
        assertEquals(4, b.int); assertEquals(-5, b.int); b.get(label); assertEquals("abcdefghijklmnopqrst", String(label, Charsets.US_ASCII))
        assertTrue(bytes.copyOfRange(b.position(), bytes.size).all { it == 0.toByte() })
    }

    @Test fun invalidOrOversizedPinsAreRejected() {
        val invalid = listOf(MapPin(1_000_001, 0, "x"), MapPin(0, -1_000_001, "x"), MapPin(0, 0, ""), MapPin(0, 0, "é"), MapPin(0, 0, "x".repeat(21)))
        invalid.forEach { pin -> try { MapPins.encode(map, listOf(pin)); fail("accepted $pin") } catch (_: IllegalArgumentException) {} }
        try { MapPins.encode(map, List(17) { MapPin(0, 0, "x") }); fail("accepted 17 pins") } catch (_: IllegalArgumentException) {}
    }

    @Test fun referencesAreWrittenAndReadBack() {
        val band = MockBand(); val data = MapPins.encode(map, listOf(MapPin(1, 2, "Cafe")))
        MapSend.writeRefs(BandFiles(band.input, band.output) { }, data)
        assertArrayEquals(data, band.files[MapPins.PATH])
        val refused = MockBand(refuseWrites = true)
        try { MapSend.writeRefs(BandFiles(refused.input, refused.output) { }, data); fail() } catch (_: BandFiles.BandException) {}
    }
}

class BandGpsStopTest {
    @Test fun stopCancelsQueuedBandStartButDoesNotCancelLaterRequest() {
        GpsRequest.consumeBandStart()
        GpsRequest.queueBandStart()
        GpsRequest.cancelBandStart()
        assertTrue(GpsRequest.consumeBandStart())
        assertFalse(GpsRequest.consumeBandStart())
        GpsRequest.queueBandStart()
        assertFalse(GpsRequest.consumeBandStart())
    }
}
