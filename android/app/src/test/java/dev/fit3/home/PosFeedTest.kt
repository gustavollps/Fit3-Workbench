package dev.fit3.home

import dev.fit3.home.map.*
import org.junit.Assert.*
import org.junit.Test

class PosFeedTest {
    /** ~1.1 km straight line north along a meridian, then 0.5 km east. */
    private val route = listOf(LatLon(47.0, 8.0), LatLon(47.005, 8.0), LatLon(47.01, 8.0), LatLon(47.01, 8.0066))

    private class Clock { var t = 0L }
    private fun band(clk: Clock, b: MockBand, extra: Long = 0) = BandFiles(b.input, b.output) { clk.t += it + (if (it == 250L) extra else 0L) }
    private fun feed(clk: Clock, src: FixSource, cancel: () -> Boolean, st: MutableList<PosFeed.Status> = ArrayList(), backoff: List<Long> = listOf(2000, 4000)) =
        PosFeed(src, { clk.t }, { clk.t += it }, cancel, { st += it }, 1000, backoff, mapForSession = { FeedMap(route.first(), route, 111) })
    private fun rec(b: MockBand) = MapPos.decode(b.files[MapPos.PATH]!!)!!

    @Test fun replaySourceWalksTheRouteAtWalkingSpeed() {
        val r = ReplaySource(route)
        val f0 = r.take(5000); assertEquals(47.0, f0.lat, 1e-9)
        val f10 = r.take(15_000)                                     // 10 s later: 14 m north
        assertEquals(14.0, Geo.haversine(LatLon(47.0, 8.0), LatLon(f10.lat, f10.lon)), 0.5)
        val end = r.take(5000 + 10_000_000)
        assertEquals(route.last().lat, end.lat, 1e-6); assertEquals(route.last().lon, end.lon, 1e-6)
    }

    @Test fun replayThroughTheFeedProgressesAndWritesOneRecordPerCycle() {
        val clk = Clock(); val b = MockBand(); val st = ArrayList<PosFeed.Status>()
        val f = feed(clk, ReplaySource(route), { clk.t >= 30_000 }, st)
        f.session(band(clk, b))
        val last = rec(b)
        assertTrue("sequence ${last.seq}", last.seq in 25..31)
        assertEquals(last.seq, f.writes)
        assertTrue(last.y / 16.0 in 30.0..60.0)                                 // ~1.4 m/s for 30 s, minus the start
        assertEquals(0, last.x / 16)
        assertTrue(last.percent!! in 0..5)
        val total = RouteProgress(route).totalM
        assertEquals(total - last.y / 16.0, last.remainingM!!.toDouble(), 3.0)
        assertEquals(last.seq, st.last().seq)
    }

    @Test fun noRecordUntilAFixArrivesThenSequenceStartsAtOne() {
        val clk = Clock(); val b = MockBand(); val src = LatestFix()
        val f = feed(clk, src, { clk.t >= 3000 })
        f.session(band(clk, b)); assertNull(b.files[MapPos.PATH])
        clk.t = 0; src.offer(Fix(47.0, 8.0, 4.0))
        feed(clk, src, { clk.t >= 500 }).session(band(clk, b))
        assertEquals(1, rec(b).seq)
    }

    @Test fun approximateFixMovesPositionAndClearsPreciseProgress() {
        val clk = Clock(); val b = MockBand(); val q = ArrayDeque(listOf(Fix(47.002, 8.0, 5.0), Fix(47.009, 8.0, 80.0)))
        val st = ArrayList<PosFeed.Status>()
        val f = feed(clk, { q.removeFirstOrNull() }, { clk.t >= 2500 }, st)
        f.session(band(clk, b))
        val r = rec(b)
        assertEquals(2, r.seq)
        assertEquals(1001.0, r.y / 16.0, 2.0)
        assertEquals(80, r.accuracyM)
        assertNull(r.percent); assertNull(r.remainingM)
        assertFalse(st.last().rejected)
    }

    @Test fun approximateFirstFixIsEnoughToShowPosition() {
        val clk = Clock(); val b = MockBand()
        feed(clk, { Fix(47.001, 8.0, 1500.1) }, { clk.t >= 500 }).session(band(clk, b))
        val r = rec(b)
        assertEquals(1, r.seq); assertEquals(1501, r.accuracyM)
        assertNull(r.percent); assertNull(r.remainingM)
    }

    @Test fun invalidFixIsNeverSent() {
        for (fix in listOf(Fix(Double.NaN, 8.0, 5.0), Fix(47.0, 181.0, 5.0), Fix(47.0, 8.0, Double.NaN))) {
            val clk = Clock(); val b = MockBand()
            feed(clk, { fix }, { clk.t >= 500 }).session(band(clk, b))
            assertNull(b.files[MapPos.PATH])
        }
    }

    @Test fun rawPositionIsSentEvenWhenOffRoute() {
        val clk = Clock(); val b = MockBand()
        feed(clk, { Fix(47.002, 8.002, 5.0) }, { clk.t >= 500 }).session(band(clk, b))
        val r = rec(b)
        assertTrue(r.x / 16.0 in 140.0..160.0); assertTrue(r.y / 16.0 in 215.0..230.0)
        assertNotNull(r.percent); assertNotNull(r.remainingM)
    }

    @Test fun areaMapUsesBandOriginAndSendsUnknownProgress() {
        val clk = Clock(); val b = MockBand()
        val bytes = MapBuilder.buildArea(MapBounds(47.095, 8.095, 47.105, 8.105), emptyList()).bytes
        b.files[MapSend.PATH] = bytes
        val f = PosFeed({ Fix(47.101, 8.102, 5.0) }, { clk.t }, { clk.t += it }, { clk.t >= 1500 },
            mapForSession = { files -> FeedMap.fromBand(files.read(MapSend.PATH, MapFile.BUDGET_BYTES)!!, bytes, route) })
        f.session(band(clk, b))
        val r = rec(b)
        assertEquals(MapSlots.crc(bytes), r.mapCrc)
        val expected = LocalFrame(LatLon(47.1, 8.1)).toLocal(LatLon(47.101, 8.102))
        assertEquals(expected.x, r.x / 16.0, 0.1); assertEquals(expected.y, r.y / 16.0, 0.1)
        assertNull(r.percent); assertNull(r.remainingM)
    }

    @Test fun mismatchedLocalMapNeverUsesStaleRouteProgress() {
        val bandMap = MapBuilder.build(route, emptyList(), 300.0).bytes
        assertNotNull(FeedMap.fromBand(bandMap, bandMap.copyOf(), route).route)
        assertNull(FeedMap.fromBand(bandMap, bandMap.copyOf().also { it[8] = (it[8].toInt() xor 1).toByte() }, route).route)
        assertNull(FeedMap.fromBand(bandMap, null, route).route)
    }

    @Test fun foundRouteForTheFedMapReplacesTheMapRouteProgress() {
        val clk = Clock(); val b = MockBand()
        val map = FeedMap(LatLon(47.0, 8.0), route, 111)
        val found = listOf(LatLon(47.001, 8.0), LatLon(47.002, 8.0))            // 111 m, the fix is at its start
        val f = PosFeed({ Fix(47.001, 8.0, 5.0) }, { clk.t }, { clk.t += it }, { clk.t >= 1500 },
            mapForTick = { map }, foundRoute = { FoundRoute(111, found, 1) })
        f.session(band(clk, b))
        val r = rec(b)
        assertEquals(111.0, r.remainingM!!.toDouble(), 3.0)                       // along the found route, not the 1.6 km map route
        val other = PosFeed({ Fix(47.001, 8.0, 5.0) }, { clk.t }, { clk.t += it }, { clk.t >= 3000 },
            mapForTick = { map }, foundRoute = { FoundRoute(222, found, 1) })
        other.session(band(clk, b))
        assertTrue(rec(b).remainingM!! > 1000)                                    // a route for another map is ignored
    }

    @Test fun switchFrameAndIdentityDuringPositionFeed() {
        val clk = Clock(); val b = MockBand(); var cycle = 0
        val a = FeedMap(LatLon(47.0, 8.0), route, 111)
        val c = FeedMap(LatLon(47.1, 8.1), null, 222)
        val f = PosFeed({ Fix(47.101, 8.102, 5.0) }, { clk.t }, { clk.t += it }, { clk.t >= 3500 },
            mapForTick = { cycle++; when (cycle) { 1 -> a; 2 -> null; else -> c } })
        f.session(band(clk, b))
        val result = rec(b)
        assertEquals(222L, result.mapCrc)
        val expected = LocalFrame(c.origin).toLocal(LatLon(47.101, 8.102))
        assertEquals(expected.x, result.x / 16.0, 0.1)
        assertEquals(expected.y, result.y / 16.0, 0.1)
        assertNull(result.percent)
        assertEquals(3, result.seq) // invalid active record suppressed the second cycle
    }

    @Test fun aSessionWithoutABandMapCannotWritePositions() {
        val clk = Clock(); val b = MockBand()
        val f = PosFeed({ Fix(47.001, 8.0, 5.0) }, { clk.t }, { clk.t += it }, { clk.t >= 1500 })
        assertThrows(IllegalStateException::class.java) { f.session(band(clk, b)) }
        assertNull(b.files[MapPos.PATH])
    }

    @Test fun noActiveMapWritesNoPositions() {
        val clk = Clock(); val b = MockBand()
        val f = PosFeed({ Fix(47.001, 8.0, 5.0) }, { clk.t }, { clk.t += it }, { clk.t >= 3500 }, mapForTick = { null })
        f.session(band(clk, b))
        assertNull(b.files[MapPos.PATH])
    }

    @Test fun slowWriteSkipsCyclesInsteadOfQueueing() {
        val clk = Clock(); val b = MockBand()
        val src = FixSource { Fix(47.001, 8.0, 5.0) }
        feed(clk, src, { clk.t >= 10_000 }).session(band(clk, b, extra = 2500))   // every write costs about 3.5 s
        val n = rec(b).seq
        assertTrue("$n writes", n in 2..4)
    }

    @Test fun stopsBetweenWritesPromptly() {
        val clk = Clock(); val b = MockBand(); var stop = false
        val f = feed(clk, { Fix(47.001, 8.0, 5.0) }, { stop })
        val files = BandFiles(b.input, b.output) { clk.t += it; if (clk.t > 4200) stop = true }
        f.session(files)
        assertTrue(clk.t < 6000)
        assertEquals(MapPos.SIZE, b.files[MapPos.PATH]!!.size)
    }

    @Test fun superviseReconnectsWithBackoffAndKeepsSequence() {
        val clk = Clock(); val b = MockBand(); val st = ArrayList<PosFeed.Status>(); var calls = 0
        val f = feed(clk, { Fix(47.001, 8.0, 5.0) }, { clk.t >= 30_000 }, st)
        f.supervise { body ->
            calls++
            when (calls) {
                1 -> throw LinkException(SyncError.BAND_UNREACHABLE, "no link")
                2 -> { val dead = BandFiles(java.io.ByteArrayInputStream(ByteArray(0)), java.io.ByteArrayOutputStream()) { clk.t += it }; body(dead) }   // dies on the first write
                else -> body(band(clk, b))
            }
        }
        assertEquals(3, calls)
        assertTrue(st.any { it.state == PosFeed.State.RECONNECTING && it.error == "no link" && it.retryInS == 2 })
        assertTrue(st.any { it.state == PosFeed.State.RECONNECTING && it.retryInS == 4 })
        assertEquals(PosFeed.State.STOPPED, st.last().state)
        assertTrue(rec(b).seq >= 20)
        assertEquals(f.writes, rec(b).seq)                          // the dead sessions wrote nothing, so the sequence starts at 1 on the first good write
    }

    @Test fun cancelDuringBackoffEndsSupervise() {
        val clk = Clock(); var stop = false
        val f = PosFeed({ null }, { clk.t }, { clk.t += it; if (clk.t > 500) stop = true }, { stop }, {}, 1000, listOf(60_000))
        f.supervise { throw java.io.IOException("down") }
        assertTrue(clk.t < 1000)
    }

    @Test fun intentionalYieldWaitsForOtherSessionWithoutErrorBackoff() {
        val clk = Clock(); val st = ArrayList<PosFeed.Status>(); var calls = 0; var stop = false
        val f = feed(clk, { null }, { stop }, st)
        f.supervise {
            when (++calls) {
                1 -> throw LinkGate.Yield()
                2, 3 -> throw LinkException(SyncError.BAND_BUSY, "another operation")
                else -> { stop = true }
            }
        }
        assertEquals(4, calls)
        assertEquals(500L, clk.t)
        assertFalse(st.any { it.error == "another operation" })
        assertEquals(PosFeed.State.STOPPED, st.last().state)
    }

    @Test fun stopWhileWaitingAfterYieldEndsPromptly() {
        val clk = Clock(); var calls = 0; var stop = false
        val f = PosFeed({ null }, { clk.t }, { clk.t += it; stop = true }, { stop })
        f.supervise { if (++calls == 1) throw LinkGate.Yield() else throw LinkException(SyncError.BAND_BUSY, "busy") }
        assertEquals(2, calls)
        assertTrue(clk.t <= 100)
    }

    @Test fun settingsAreWrittenAtSessionStartAndWhenTheyChange() {
        val clk = Clock(); val b = MockBand(); var cfg = MapCfg(60)
        val f = PosFeed({ Fix(47.001, 8.0, 5.0) }, { clk.t }, { clk.t += it; if (clk.t > 1500) cfg = MapCfg(0) }, { clk.t >= 3500 }, {}, 1000, listOf(2000), { cfg }, mapForSession = { FeedMap(route.first(), route, 111) })
        f.session(band(clk, b))
        assertEquals(MapCfg(0), MapCfg.decode(b.files[MapCfg.PATH]!!))
        assertNotNull(b.files[MapPos.PATH])
    }

    @Test fun noSettingsMeansNoFileWritten() {
        val clk = Clock(); val b = MockBand()
        feed(clk, { Fix(47.001, 8.0, 5.0) }, { clk.t >= 1500 }).session(band(clk, b))
        assertNull(b.files[MapCfg.PATH])
    }

    @Test fun aNewSessionWritesTheSettingsAgain() {
        val clk = Clock(); val b = MockBand()
        fun run(until: Long) { PosFeed({ Fix(47.001, 8.0, 5.0) }, { clk.t }, { clk.t += it }, { clk.t >= until }, {}, 1000, listOf(2000), { MapCfg(30) }, mapForSession = { FeedMap(route.first(), route, 111) }).session(band(clk, b)) }
        run(1500); b.files.remove(MapCfg.PATH); run(3000)
        assertEquals(MapCfg(30), MapCfg.decode(b.files[MapCfg.PATH]!!))
    }
}
