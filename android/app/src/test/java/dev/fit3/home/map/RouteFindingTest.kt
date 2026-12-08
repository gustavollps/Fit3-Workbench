package dev.fit3.home.map

import dev.fit3.home.KnownMap
import dev.fit3.home.OverlayStore
import dev.fit3.home.RouteFinder
import org.junit.Assert.*
import org.junit.Test

class RouteFindingTest {
    // ---- the strict parser ----
    @Test fun parsesEveryModeAndTheExtremes() {
        assertEquals(RouteRequest(TravelMode.CAR, 12, -34, 0xabcdef01L), RouteRequest.parse("GO c 12 -34 abcdef01"))
        assertEquals(RouteRequest(TravelMode.BIKE, 0, 0, 0L), RouteRequest.parse("GO b 0 0 00000000"))
        assertEquals(RouteRequest(TravelMode.WALK, -32768, 32767, 0xffffffffL), RouteRequest.parse("GO w -32768 32767 ffffffff"))
    }
    @Test fun refusesMalformedRequests() {
        for (bad in listOf(null, "", "GO", "GO c 1 2", "GO c 1 2 abcdef0", "GO c 1 2 abcdef012", "GO c 1 2 ABCDEF01", "GO c 1 2 abcdefg1", "GO x 1 2 abcdef01", "GO C 1 2 abcdef01",
            "GO c 01 2 abcdef01", "GO c +1 2 abcdef01", "GO c -0 2 abcdef01", "GO c 1.5 2 abcdef01", "GO c 32768 2 abcdef01", "GO c 1 -32769 abcdef01", "GO c 123456 2 abcdef01",
            "GO c 1 2 abcdef01 ", " GO c 1 2 abcdef01", "GO  c 1 2 abcdef01", "GO c 1 2 abcdef01\n", "GO c 1\t2 abcdef01", "go c 1 2 abcdef01", "GO c 1 2 abcdef01 extra",
            "GO c ١ 2 abcdef01", "GO ON", "GPS ON", "GO c 1 2 abcdef01" + "0".repeat(40)))
            assertNull("[$bad]", RouteRequest.parse(bad))
    }
    @Test fun claimsAnythingStartingGoButNotSceneLabels() {
        assertTrue(RouteRequest.claims("GO c 1")); assertTrue(RouteRequest.claims("GO c 1 2 abcdef01"))
        assertFalse(RouteRequest.claims("GPS ON")); assertFalse(RouteRequest.claims("GOAL")); assertFalse(RouteRequest.claims(null)); assertFalse(RouteRequest.claims("GO "+"x".repeat(80)))
    }

    // ---- admission: one job, fresh within 15 s, duplicates ----
    @Test fun admissionAdmitsOneAndDropsDuplicatesAndLate() {
        var now = 1_000L; val a = RouteAdmission { now }
        val (v1, stamp) = a.claim("GO c 1 2 abcdef01"); assertEquals(RouteAdmission.Verdict.ADMIT, v1); assertEquals(1_000L, stamp)
        assertEquals(RouteAdmission.Verdict.DUPLICATE, a.claim("GO c 1 2 abcdef01").first)       // the bridge delivered it twice
        assertEquals(RouteAdmission.Verdict.BUSY, a.claim("GO w 5 6 abcdef01").first)             // a different one while this runs
        now += 14_999; assertTrue(a.fresh(stamp!!)); now += 2; assertFalse(a.fresh(stamp))
        now -= 15_001; a.release()
        assertEquals(RouteAdmission.Verdict.DUPLICATE, a.claim("GO c 1 2 abcdef01").first)       // still inside the window after the job ended
        assertEquals(RouteAdmission.Verdict.ADMIT, a.claim("GO w 5 6 abcdef01").first)
        a.release(); now += 20_000
        assertEquals(RouteAdmission.Verdict.ADMIT, a.claim("GO c 1 2 abcdef01").first)           // the same point held again later is a new request
        assertFalse(a.fresh(-1L - 100_000))                                                      // a stamp from the future or ancient is never fresh
    }

    // ---- the overlay file ----
    private val frame = LocalFrame(LatLon(47.0, 8.0))
    private fun line(vararg m: Pair<Double, Double>) = m.map { frame.toLatLon(Pt(it.first, it.second)) }

    @Test fun overlayRoundTripsAndKeepsTheBandRules() {
        val built = RouteOverlay.build(MapUnits(LatLon(47.0, 8.0)), line(0.0 to 0.0, 1000.0 to 0.0, 1000.0 to 700.0), 0x11223344L, 7) as RouteOverlay.Built.Ok
        assertEquals(RouteOverlay.HEADER + 4 * built.points, built.bytes.size)
        assertTrue(built.bytes.size <= RouteOverlay.MAX_BYTES)
        assertEquals(1700L, built.lengthM, )
        val (crc, pts) = RouteOverlay.decode(built.bytes)!!
        assertEquals(0x11223344L, crc); assertEquals(built.points, pts.size)
        assertArrayEquals(intArrayOf(0, 0), pts.first()); assertArrayEquals(intArrayOf(1000, 700), pts.last())
        assertEquals(7, java.nio.ByteBuffer.wrap(built.bytes).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt(4))
    }
    @Test fun overlayOnAScaledMapCutsAndStaysInsideTheBandRule() {
        val u = MapUnits(LatLon(47.0, 8.0), 2)
        val built = RouteOverlay.build(u, line(-20000.0 to 0.0, 20000.0 to 0.0), 5L, 1) as RouteOverlay.Built.Ok      // 40 km: beyond i16 metres from the origin's frame ends, fine in 2 m units
        val (_, pts) = RouteOverlay.decode(built.bytes, 2)!!
        assertTrue(pts.first()[0] < -9990 && pts.last()[0] > 9990)
        assertEquals(40000.0, built.lengthM.toDouble(), 40.0)
    }
    @Test fun overlayFailureClasses() {
        assertSame(RouteOverlay.Built.Empty, RouteOverlay.build(MapUnits(LatLon(47.0, 8.0)), line(5.0 to 5.0, 5.2 to 5.1), 1, 1))                    // start and end on the same metre
        assertSame(RouteOverlay.Built.TooFar, RouteOverlay.build(MapUnits(LatLon(47.0, 8.0)), line(0.0 to 0.0, 40_000.0 to 0.0), 1, 1))              // outside the 16-bit map range
        assertSame(RouteOverlay.Built.TooFar, RouteOverlay.build(MapUnits(LatLon(47.0, 8.0)), line(0.0 to 0.0, 0.0 to -33_000.0), 1, 1))
        // within range but over the point cap: a zig-zag that simplification keeps, 27 km long
        val zig = (0..450).map { (it * 60.0) to (if (it % 2 == 0) 0.0 else 40.0) }
        assertSame(RouteOverlay.Built.TooFar, RouteOverlay.build(MapUnits(LatLon(47.0, 8.0)), zig.map { frame.toLatLon(Pt(it.first, it.second)) }, 1, 1))
        assertSame(RouteOverlay.Built.TooFar, RouteOverlay.build(MapUnits(LatLon(47.0, 8.0)), listOf(LatLon(47.0, 8.0), LatLon(Double.NaN, 8.0)), 1, 1))
    }
    @Test fun mapUnitsIsTheOnlyConversionAndHonoursAScale() {
        val u1 = MapUnits(LatLon(47.0, 8.0)); val u4 = MapUnits(LatLon(47.0, 8.0), 4)
        val p = u1.toLatLon(400, -300)
        assertArrayEquals(intArrayOf(400, -300), u1.toUnits(p)); assertArrayEquals(intArrayOf(100, -75), u4.toUnits(p))
        val back = u4.toLatLon(100, -75); assertEquals(p.lat, back.lat, 1e-7); assertEquals(p.lon, back.lon, 1e-7)
        assertNull(u1.toUnits(u1.toLatLon(0, 0).let { LatLon(it.lat, it.lon + 1.0) }))          // 76 km east: outside i16 metres
        assertNotNull(u4.toUnits(u1.toLatLon(0, 0).let { LatLon(it.lat, it.lon + 0.5) }))        // the same distance fits at scale 4 (38 km east)
        assertNull(u1.toUnits(LatLon(Double.NaN, 8.0))); assertThrows(IllegalArgumentException::class.java) { MapUnits(LatLon(0.0, 0.0), 0) }
    }
    @Test fun statusFileFormat() {
        val b = RouteStatus.encode(5, RouteOutcome.NET)
        assertArrayEquals(byteArrayOf('R'.code.toByte(), 'R'.code.toByte(), 'S'.code.toByte(), '1'.code.toByte(), 5, 16, 0, 0), b)
        assertEquals(1, RouteStatus.nextSeq(0)); assertEquals(255, RouteStatus.nextSeq(254)); assertEquals(1, RouteStatus.nextSeq(255))
        assertThrows(IllegalArgumentException::class.java) { RouteStatus.encode(0, RouteOutcome.OK) }
        assertEquals((10..21).toList(), RouteOutcome.values().map { it.code })
    }

    // ---- the finder: one test per failure class ----
    private val origin = LatLon(47.0, 8.0)
    private val goodLine = line(0.0 to 0.0, 400.0 to 0.0, 400.0 to 300.0)
    private class Store(val result: (ByteArray) -> ByteArray?) : OverlayStore { var writes = 0; var last: ByteArray? = null
        override fun writeAndRead(bytes: ByteArray): ByteArray? { writes++; last = bytes; return result(bytes) } }
    private fun finder(map: KnownMap? = KnownMap(origin, null), start: LatLon? = origin, routers: List<(LatLon, LatLon, TravelMode) -> List<LatLon>> = listOf { _, _, _ -> goodLine },
                       store: Store = Store { it }, fresh: Boolean = true) =
        RouteFinder({ map }, { start }, routers, store, { fresh }) to store
    private val req = RouteRequest(TravelMode.WALK, 400, 300, 0xabL)
    private fun failing(kind: RouteException.Kind): (LatLon, LatLon, TravelMode) -> List<LatLon> = { _, _, _ -> throw RouteException(kind, "x") }

    @Test fun successWritesVerifiesAndReportsOk() {
        val (f, s) = finder(); assertEquals(RouteOutcome.OK, f.run(req, 9)); assertEquals(1, s.writes); assertNotNull(RouteOverlay.decode(s.last!!))
    }
    @Test fun modeAndPointsReachTheRouter() {
        var seen: Triple<LatLon, LatLon, TravelMode>? = null
        val (f, _) = finder(start = LatLon(47.5, 8.5), routers = listOf { a, b, m -> seen = Triple(a, b, m); goodLine })
        f.run(RouteRequest(TravelMode.BIKE, 400, 300, 1), 1)
        assertEquals(TravelMode.BIKE, seen!!.third); assertEquals(LatLon(47.5, 8.5), seen!!.first)
        val back = frame.toLocal(seen!!.second); assertEquals(400.0, back.x, 0.01); assertEquals(300.0, back.y, 0.01)
    }
    @Test fun expiredBeforeAnythingElseAndNothingWritten() {
        val (f, s) = finder(fresh = false); assertEquals(RouteOutcome.EXPIRED, f.run(req, 1)); assertEquals(0, s.writes)
    }
    @Test fun expiredWhileFallingBackBetweenRouters() {
        var n = 0; val (f, s) = finder(routers = listOf(failing(RouteException.Kind.NET), { _, _, _ -> goodLine }))
        val g = RouteFinder({ KnownMap(origin, null) }, { origin }, listOf(failing(RouteException.Kind.NET), { _, _, _ -> goodLine }), s, { n++ == 0 })
        assertEquals(RouteOutcome.EXPIRED, g.run(req, 1)); assertEquals(0, s.writes); assertNotNull(f)
    }
    @Test fun unknownMapMismatch() { val (f, s) = finder(map = null); assertEquals(RouteOutcome.UNKNOWN_MAP, f.run(req, 1)); assertEquals(0, s.writes) }
    @Test fun noStartWithoutFixOrRouteButRouteStartIsUsed() {
        val (f, s) = finder(start = null); assertEquals(RouteOutcome.NO_START, f.run(req, 1)); assertEquals(0, s.writes)
        var from: LatLon? = null
        val (g, _) = finder(map = KnownMap(origin, listOf(LatLon(47.01, 8.01), LatLon(47.02, 8.02))), start = null, routers = listOf { a, _, _ -> from = a; goodLine })
        assertEquals(RouteOutcome.OK, g.run(req, 1)); assertEquals(LatLon(47.01, 8.01), from)
    }
    @Test fun noRouteIsFinalAndSkipsTheFallback() {
        var second = false
        val (f, s) = finder(routers = listOf(failing(RouteException.Kind.NO_ROUTE), { _, _, _ -> second = true; goodLine }))
        assertEquals(RouteOutcome.NO_ROUTE, f.run(req, 1)); assertFalse(second); assertEquals(0, s.writes)
    }
    @Test fun serviceFailuresFallThroughAndReportTheLastClass() {
        for ((kind, code) in listOf(RouteException.Kind.NET to RouteOutcome.NET, RouteException.Kind.REFUSED to RouteOutcome.REFUSED, RouteException.Kind.BAD_ANSWER to RouteOutcome.BAD_ANSWER)) {
            val (f, s) = finder(routers = listOf(failing(kind))); assertEquals(code, f.run(req, 1)); assertEquals(0, s.writes)
        }
        val (g, s) = finder(routers = listOf(failing(RouteException.Kind.REFUSED), failing(RouteException.Kind.NET)))      // Google refuses, OpenStreetMap is offline
        assertEquals(RouteOutcome.NET, g.run(req, 1)); assertEquals(0, s.writes)
        val (h, t) = finder(routers = listOf(failing(RouteException.Kind.NET), { _, _, _ -> goodLine }))                    // Google down, OpenStreetMap answers
        assertEquals(RouteOutcome.OK, h.run(req, 1)); assertEquals(1, t.writes)
    }
    @Test fun anyOtherRouterErrorIsABadAnswer() {
        val (f, s) = finder(routers = listOf { _, _, _ -> throw IllegalStateException("boom") }); assertEquals(RouteOutcome.BAD_ANSWER, f.run(req, 1)); assertEquals(0, s.writes)
        val (g, _) = finder(routers = listOf { _, _, _ -> throw java.io.IOException("reset") }); assertEquals(RouteOutcome.BAD_ANSWER, g.run(req, 1))
        val (h, _) = finder(routers = emptyList()); assertEquals(RouteOutcome.BAD_ANSWER, h.run(req, 1))
    }
    @Test fun tooFarEmptyAndTooLongTouchNothing() {
        val (f, s) = finder(routers = listOf { _, _, _ -> line(0.0 to 0.0, 50_000.0 to 0.0) }); assertEquals(RouteOutcome.TOO_FAR, f.run(req, 1)); assertEquals(0, s.writes)
        val (g, t) = finder(routers = listOf { _, _, _ -> line(3.0 to 3.0, 3.1 to 3.1) }); assertEquals(RouteOutcome.NO_ROUTE, g.run(req, 1)); assertEquals(0, t.writes)
    }
    @Test fun overlayWriteFailureAndReadBackMismatch() {
        val (f, _) = finder(store = Store { throw java.io.IOException("link down") }); assertEquals(RouteOutcome.WRITE_FAIL, f.run(req, 1))
        val (g, _) = finder(store = Store { null }); assertEquals(RouteOutcome.VERIFY_FAIL, g.run(req, 1))
        val (h, _) = finder(store = Store { it.copyOf().also { c -> c[c.size - 1] = (c[c.size - 1] + 1).toByte() } }); assertEquals(RouteOutcome.VERIFY_FAIL, h.run(req, 1))
        val (i, _) = finder(store = Store { it.copyOf(it.size - 4) }); assertEquals(RouteOutcome.VERIFY_FAIL, i.run(req, 1))
    }

    // ---- the routers' failure classes (fake HTTP) ----
    private class Fake(val answer: (String) -> LinkResponse) : LinkHttp {
        override fun get(url: String) = answer(url)
        override fun postJson(url: String, headers: Map<String, String>, body: String) = answer(url)
    }
    private fun kind(http: LinkHttp, provider: RoutingProvider, key: String = "K"): RouteException.Kind? =
        try { MapsImport(http, key, provider = provider).routeBetween(LatLon(47.0, 8.0), LatLon(47.1, 8.1), TravelMode.WALK); null } catch (e: RouteException) { e.kind }
    private fun res(status: Int, body: String) = LinkResponse(status, null, body)
    private fun googleError(status: String, http: Int = 400) = res(http, """{"error":{"status":"$status","message":"m"}}""")

    @Test fun googleFailureClasses() {
        val g = RoutingProvider.GOOGLE
        assertEquals(RouteException.Kind.NO_ROUTE, kind(Fake { res(200, """{"routes":[]}""") }, g))                                  // ZERO_RESULTS
        assertEquals(RouteException.Kind.NO_ROUTE, kind(Fake { res(200, "{}") }, g))
        assertEquals(RouteException.Kind.NO_ROUTE, kind(Fake { googleError("INVALID_ARGUMENT") }, g))                                // not routable
        assertEquals(RouteException.Kind.REFUSED, kind(Fake { googleError("PERMISSION_DENIED", 403) }, g))
        assertEquals(RouteException.Kind.REFUSED, kind(Fake { googleError("UNAUTHENTICATED", 401) }, g))
        assertEquals(RouteException.Kind.REFUSED, kind(Fake { googleError("RESOURCE_EXHAUSTED", 429) }, g))                          // quota
        assertEquals(RouteException.Kind.REFUSED, kind(Fake { googleError("WHATEVER", 400) }, g))
        assertEquals(RouteException.Kind.NET, kind(Fake { googleError("UNAVAILABLE", 503) }, g))
        assertEquals(RouteException.Kind.NET, kind(Fake { throw java.net.SocketTimeoutException("timeout") }, g))                  // timeout
        assertEquals(RouteException.Kind.NET, kind(Fake { throw java.net.UnknownHostException("offline") }, g))                    // network down
        assertEquals(RouteException.Kind.NET, kind(Fake { res(502, "<html>bad gateway</html>") }, g))
        assertEquals(RouteException.Kind.BAD_ANSWER, kind(Fake { res(200, "not json") }, g))
        assertEquals(RouteException.Kind.BAD_ANSWER, kind(Fake { res(200, """{"routes":[{"polyline":{"encodedPolyline":"_p~iF~ps|U_ulLnnqC_mqNvxq`@"}}]}""".replace("`@", "`@") .replace("_p~iF~ps|U_ulLnnqC_mqNvxq`@", "~")) }, g))   // truncated polyline
        assertEquals(RouteException.Kind.REFUSED, kind(Fake { throw AssertionError("must not call") }, g, key = ""))               // no key
    }
    @Test fun openStreetMapFailureClasses() {
        val o = RoutingProvider.OPENSTREETMAP
        assertEquals(RouteException.Kind.NO_ROUTE, kind(Fake { res(200, """{"code":"NoRoute"}""") }, o))
        assertEquals(RouteException.Kind.NO_ROUTE, kind(Fake { res(400, """{"code":"NoSegment"}""") }, o))
        assertEquals(RouteException.Kind.REFUSED, kind(Fake { res(429, "Too many requests") }, o))
        assertEquals(RouteException.Kind.NET, kind(Fake { res(503, "down") }, o))
        assertEquals(RouteException.Kind.NET, kind(Fake { throw java.io.IOException("reset") }, o))
        assertEquals(RouteException.Kind.BAD_ANSWER, kind(Fake { res(200, "garbage") }, o))
        assertEquals(RouteException.Kind.BAD_ANSWER, kind(Fake { res(200, """{"code":"Ok"}""") }, o))
        assertEquals(RouteException.Kind.BAD_ANSWER, kind(Fake { res(200, """{"code":"Ok","routes":[{"geometry":{"coordinates":[[8.0,47.0]]}}]}""") }, o))
        assertEquals(RouteException.Kind.BAD_ANSWER, kind(Fake { res(200, """{"code":"Ok","routes":[{"geometry":{"coordinates":[["x"],[1]]}}]}""") }, o))
    }
    @Test fun routeBetweenUsesTheTravelModeProfileAndGoogleMode() {
        val urls = ArrayList<String>(); val modes = ArrayList<String>()
        val osm = Fake { urls += it; res(200, """{"code":"Ok","routes":[{"geometry":{"coordinates":[[8.0,47.0],[8.1,47.1]]}}]}""") }
        for (m in TravelMode.values()) MapsImport(osm, "", provider = RoutingProvider.OPENSTREETMAP).routeBetween(LatLon(47.0, 8.0), LatLon(47.1, 8.1), m)
        assertTrue(urls[0].contains("routed-foot")); assertTrue(urls[1].contains("routed-bike")); assertTrue(urls[2].contains("routed-car"))
        val google = object : LinkHttp {
            override fun get(url: String) = throw AssertionError()
            override fun postJson(url: String, headers: Map<String, String>, body: String): LinkResponse { modes += org.json.JSONObject(body).getString("travelMode"); return res(200, """{"routes":[{"polyline":{"encodedPolyline":"_p~iF~ps|U_ulLnnqC"}}]}""") }
        }
        for (m in TravelMode.values()) MapsImport(google, "K").routeBetween(LatLon(47.0, 8.0), LatLon(47.1, 8.1), m)
        assertEquals(listOf("WALK", "BICYCLE", "DRIVE"), modes)
    }
}
