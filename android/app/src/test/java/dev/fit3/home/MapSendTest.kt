package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class MapSendTest {
    @Test fun writesAndVerifiesMapFile() {
        val b = MockBand(); val data = ByteArray(90_000) { (it * 5).toByte() }
        MapSend.write(BandFiles(b.input, b.output) { }, data)
        assertArrayEquals(data, b.files[MapSlots.maps[0]])
    }

    @Test fun refusedWriteFails() {
        val b = MockBand(refuseWrites = true)
        try { MapSend.write(BandFiles(b.input, b.output) { }, ByteArray(100)); fail() } catch (_: BandFiles.BandException) {}
    }
}

class PosProbeTest {
    @Test fun recordLayout() {
        val r = PosProbe.record(0x01020304, -5, 7)
        assertEquals(16, r.size); assertEquals("POS1", String(r, 0, 4))
        assertArrayEquals(byteArrayOf(4, 3, 2, 1), r.copyOfRange(4, 8)); assertEquals(-5, r[8].toInt() or (r[9].toInt() shl 8) or (r[10].toInt() shl 16) or (r[11].toInt() shl 24))
    }

    @Test fun writesEverySecondAndVerifies() {
        val b = MockBand(); var now = 0L
        val rep = PosProbe.run(BandFiles(b.input, b.output) { }, 25, clock = { now }, pause = { now += it }, readbackEvery = 10)
        assertNull(rep.failure); assertEquals(25, rep.sent); assertEquals(2, rep.readbacks); assertEquals(0, rep.readbackBad)
        assertArrayEquals(PosProbe.record(25, PosProbe.circle(25).first, PosProbe.circle(25).second), b.files[PosProbe.PATH])
        assertEquals(24_000L, rep.elapsedMs)
    }

    @Test fun failureEndsTheRunAndIsReported() {
        val b = MockBand(refuseWrites = true)
        val rep = PosProbe.run(BandFiles(b.input, b.output) { }, 5, clock = { 0L }, pause = { })
        assertEquals(0, rep.sent); assertNotNull(rep.failure); assertTrue(rep.text().startsWith("STOPPED"))
    }

    @Test fun cancelStopsBetweenWrites() {
        val b = MockBand(); var n = 0
        val rep = PosProbe.run(BandFiles(b.input, b.output) { }, 10, clock = { 0L }, pause = { }, cancelled = { n++ >= 3 })
        assertEquals(3, rep.sent); assertTrue(rep.cancelled)
    }
}
