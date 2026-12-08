package dev.fit3.home.map

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

class GeoGpxSimplifyTest {
    @Test fun projectionRoundTripAndScale() {
        val f = LocalFrame(LatLon(48.0, 11.0))
        val p = f.toLocal(LatLon(48.001, 11.001))
        assertEquals(111.2, p.y, 0.5)
        assertEquals(74.4, p.x, 0.5)
        val back = f.toLatLon(p)
        assertEquals(48.001, back.lat, 1e-9)
        assertEquals(11.001, back.lon, 1e-9)
    }

    @Test fun haversineMatchesLocal() {
        val a = LatLon(48.0, 11.0)
        val b = LatLon(48.01, 11.01)
        val p = LocalFrame(a).toLocal(b)
        assertEquals(Geo.haversine(a, b), Math.hypot(p.x, p.y), 2.0)
    }

    @Test fun segmentDistance() {
        assertEquals(5.0, Geo.distToSegment(Pt(5.0, 5.0), Pt(0.0, 0.0), Pt(10.0, 0.0)), 1e-9)
        assertEquals(5.0, Geo.distToSegment(Pt(-3.0, 4.0), Pt(0.0, 0.0), Pt(10.0, 0.0)), 1e-9)
        assertEquals(5.0, Geo.distToSegment(Pt(3.0, 4.0), Pt(0.0, 0.0), Pt(0.0, 0.0)), 1e-9)
    }

    private val gpx11 = """<?xml version="1.0"?><gpx version="1.1" xmlns="http://www.topografix.com/GPX/1/1">
        <wpt lat="1" lon="1"/><trk><trkseg><trkpt lat="48.0" lon="11.0"><ele>1</ele></trkpt>
        <trkpt lat="48.001" lon="11.0"/></trkseg><trkseg><trkpt lat="48.002" lon="11.0"/></trkseg></trk></gpx>"""

    @Test fun parsesTrack() {
        val r = GpxRoute.parse(gpx11)
        assertEquals(3, r.size)
        assertEquals(48.002, r[2].lat, 1e-9)
    }

    @Test fun fallsBackToRoute() {
        val r = GpxRoute.parse("""<gpx version="1.0"><rte><rtept lat="1" lon="2"/><rtept lat="1.1" lon="2"/></rte></gpx>""")
        assertEquals(2, r.size)
    }

    @Test fun rejectsBad() {
        for (t in listOf(
            "<gpx/>",
            """<gpx><wpt lat="1" lon="1"/><wpt lat="2" lon="2"/></gpx>""",
            """<gpx><trk><trkseg><trkpt lat="1" lon="1"/></trkseg></trk></gpx>""",
            "not xml",
            """<gpx><trk><trkseg><trkpt lat="x" lon="1"/><trkpt lat="1" lon="1"/></trkseg></trk></gpx>""",
        )) {
            try { GpxRoute.parse(t); fail("accepted: $t") } catch (_: GpxException) {}
        }
    }

    @Test fun douglasPeucker() {
        val pts = listOf(Pt(0.0, 0.0), Pt(50.0, 1.0), Pt(100.0, 0.0), Pt(150.0, 40.0))
        val s = Simplify.douglasPeucker(pts, 3.0)
        assertEquals(listOf(Pt(0.0, 0.0), Pt(100.0, 0.0), Pt(150.0, 40.0)), s)
    }

    @Test fun cutLong() {
        val c = Simplify.cutLong(listOf(Pt(0.0, 0.0), Pt(500.0, 0.0), Pt(500.0, 10.0)), 128.0)
        for (i in 1 until c.size) assertTrue(Geo.dist(c[i - 1], c[i]) <= 128.0 + 1e-9)
        assertEquals(Pt(500.0, 10.0), c.last())
        assertEquals(6, c.size)
    }
}
