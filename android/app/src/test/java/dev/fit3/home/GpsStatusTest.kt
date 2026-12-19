package dev.fit3.home

import dev.fit3.home.map.*
import dev.fit3.home.map.GpsStatus.Reason
import dev.fit3.home.map.GpsStatus.State
import org.junit.Assert.*
import org.junit.Test

class GpsStatusTest {
    private val route = listOf(LatLon(47.0, 8.0), LatLon(47.01, 8.0))
    private class Clock { var t = 0L }
    private fun band(clk: Clock, b: MockBand) = BandFiles(b.input, b.output) { clk.t += it }
    private fun st(b: MockBand) = GpsStatus.decode(b.files[GpsStatus.PATH]!!)!!

    @Test fun codecRoundTripAndLayout() {
        val r = GpsStatus(0x01020304, State.UNAVAILABLE, Reason.LOCATION_OFF)
        val e = r.encode()
        assertEquals(12, e.size)
        assertArrayEquals(byteArrayOf('G'.code.toByte(), 'P'.code.toByte(), 'S'.code.toByte(), '1'.code.toByte(), 4, 3, 2, 1, 2, 2, 0, 0), e)
        assertEquals(r, GpsStatus.decode(e))
        val startRequired = GpsStatus(2, State.UNAVAILABLE, Reason.START_REQUIRED)
        assertEquals(startRequired, GpsStatus.decode(startRequired.encode()))
        val more = GpsStatus(3, State.UNAVAILABLE, Reason.PERMISSIONS)
        assertEquals(more, GpsStatus.decode(more.encode()))
        assertNull(GpsStatus.decode(e.copyOf(11))); assertNull(GpsStatus.decode(e.copyOf(13)))
        assertNull(GpsStatus.decode(e.copyOf().also { it[0] = 'X'.code.toByte() }))
        assertNull(GpsStatus.decode(e.copyOf().also { it[8] = 9 })); assertNull(GpsStatus.decode(e.copyOf().also { it[9] = 8 }))
    }

    @Test fun evaluateOrder() {
        fun ev(perm: Boolean = true, exists: Boolean = true, on: Boolean = true, fix: Boolean = false, ms: Long = 1000) = GpsStatus.evaluate(perm, exists, on, fix, ms)
        assertEquals(State.ACQUIRING to Reason.NONE, ev())
        assertEquals(State.ACQUIRING to Reason.NONE, ev(ms = GpsStatus.FIX_TIMEOUT_MS - 1))
        assertEquals(State.UNAVAILABLE to Reason.TIMEOUT, ev(ms = GpsStatus.FIX_TIMEOUT_MS))
        assertEquals(State.UNAVAILABLE to Reason.PERMISSION, ev(perm = false, on = false, fix = true))
        assertEquals(State.UNAVAILABLE to Reason.LOCATION_OFF, ev(on = false))
        assertEquals(State.UNAVAILABLE to Reason.PROVIDER, ev(exists = false, on = false))
        assertEquals(State.UNAVAILABLE to Reason.LOCATION_OFF, ev(fix = true, on = false, ms = 999_999))
        assertEquals(State.UNAVAILABLE to Reason.PROVIDER, ev(fix = true, exists = false))
        assertEquals(State.IDLE to Reason.NONE, ev(fix = true, ms = 999_999))
        // A missing blocking permission (background location) is the likely cause of a timeout, never of a fix that exists or of the first seconds.
        fun evp(fix: Boolean = false, ms: Long) = GpsStatus.evaluate(true, true, true, fix, ms, otherPermissionsMissing = true)
        assertEquals(State.ACQUIRING to Reason.NONE, evp(ms = 1000))
        assertEquals(State.UNAVAILABLE to Reason.PERMISSIONS, evp(ms = GpsStatus.FIX_TIMEOUT_MS))
        assertEquals(State.IDLE to Reason.NONE, evp(fix = true, ms = 999_999))
    }

    @Test fun feedAnnouncesAcquiringThenOneIdleRecordWhenTheFixArrives() {
        val clk = Clock(); val b = MockBand(); val src = LatestFix(); val states = ArrayList<State>()
        val f = PosFeed(route, src, { clk.t }, { clk.t += it; if (clk.t == 5000L) src.offer(Fix(47.001, 8.0, 5.0))
                b.files[GpsStatus.PATH]?.let { d -> GpsStatus.decode(d)?.let { if (states.isEmpty() || states.last() != it.state) states += it.state } } },
            { clk.t >= 9000 }, {}, 1000, listOf(2000), { null }, {}, { fix, ms -> GpsStatus.evaluate(true, true, true, fix, ms) })
        f.session(band(clk, b))
        assertEquals(listOf(State.ACQUIRING, State.IDLE), states)
        assertNotNull(b.files[MapPos.PATH])
    }

    @Test fun acquiringHeartbeatEveryTwoSecondsAndUnavailableOnTimeout() {
        val clk = Clock(); val b = MockBand(); val written = ArrayList<GpsStatus>()
        val f = PosFeed(route, { null }, { clk.t }, { clk.t += it; b.files[GpsStatus.PATH]?.let { d -> GpsStatus.decode(d)?.let { if (written.lastOrNull() != it) written += it } } },
            { clk.t >= 100_000 }, {}, 1000, listOf(2000), { null }, {}, { fix, ms -> GpsStatus.evaluate(true, true, true, fix, ms) })
        f.session(band(clk, b))
        assertEquals(State.ACQUIRING, written.first().state)
        val acq = written.filter { it.state == State.ACQUIRING }
        assertTrue("heartbeats ${acq.size}", acq.size in 43..46)            // 90 s at one record per 2 s
        assertTrue(acq.zipWithNext().all { (a, c) -> c.seq == a.seq + 1 })
        assertEquals(State.UNAVAILABLE, written.last().state); assertEquals(Reason.TIMEOUT, written.last().reason)
        assertNull(b.files[MapPos.PATH])
    }

    @Test fun providerOffIsReportedAtOnceAndRecovers() {
        val clk = Clock(); val b = MockBand(); var on = false
        val f = PosFeed(route, { null }, { clk.t }, { clk.t += it; if (clk.t > 3000) on = true }, { clk.t >= 6000 }, {}, 1000, listOf(2000), { null }, {},
            { fix, ms -> GpsStatus.evaluate(true, true, on, fix, ms) })
        f.session(band(clk, b))
        assertEquals(State.ACQUIRING, st(b).state)
    }

    @Test fun permissionDeniedFirstRecordIsUnavailable() {
        val clk = Clock(); val b = MockBand()
        PosFeed(route, { null }, { clk.t }, { clk.t += it }, { clk.t >= 1500 }, {}, 1000, listOf(2000), { null }, {},
            { fix, ms -> GpsStatus.evaluate(false, true, true, fix, ms) }).session(band(clk, b))
        assertEquals(GpsStatus(st(b).seq, State.UNAVAILABLE, Reason.PERMISSION), st(b))
    }

    @Test fun defaultFeedWritesNoStatusFile() {   // replay and the older tests: IDLE all along writes nothing
        val clk = Clock(); val b = MockBand()
        PosFeed(route, ReplaySource(route), { clk.t }, { clk.t += it }, { clk.t >= 3000 }).session(band(clk, b))
        assertNull(b.files[GpsStatus.PATH])
    }
}
