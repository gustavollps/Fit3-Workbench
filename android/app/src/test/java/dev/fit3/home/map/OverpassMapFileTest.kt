package dev.fit3.home.map

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

class OverpassMapFileTest {
    private val frame = LocalFrame(LatLon(48.0, 11.0))
    private fun ll(x: Double, y: Double) = frame.toLatLon(Pt(x, y))
    private fun way(id: Long, hw: String, vararg p: Pair<Double, Double>) = OsmWay(id, hw, p.map { ll(it.first, it.second) })
    private val route = listOf(ll(0.0, 0.0), ll(2000.0, 0.0))

    @Test fun routeOnlyHasNavigableRouteAndNoMapFeatures() {
        val built = MapBuilder.build(route, emptyList(), 300.0)
        val decoded = MapFile.decode(built.bytes)
        assertEquals("MAP1", String(built.bytes.copyOfRange(0, 4)))
        assertTrue(decoded.roads.isEmpty())
        assertTrue(decoded.waterways.isEmpty())
        assertTrue(decoded.waterAreas.isEmpty())
        assertTrue(decoded.route.size >= 2)
        assertTrue(kotlin.math.abs(decoded.routeLengthM - 2000L) <= 1L)
        assertFalse(built.overBudget)
    }

    @Test fun queryBuild() {
        val dense = (0..1000).map { ll(it * 5.0, Math.sin(it / 20.0) * 200) }
        val q = OverpassQuery.build(dense, 300.0)
        assertTrue(q.queryPoints <= 150)
        assertTrue(q.radiusM > 300.0)
        assertTrue(q.text.startsWith("[out:json][timeout:60];(way(around:${q.radiusM.toInt()},48.000000,11.000000,"))
        assertTrue(q.text.contains(")[\"highway\"];way(around:"))
        assertTrue(q.text.contains(")[\"waterway\"~\"^(river|stream|canal|drain|ditch)$\"];"))
        assertTrue(q.text.contains(")[\"natural\"=\"water\"];relation(around:"))
        assertTrue(q.text.endsWith(")[\"natural\"=\"water\"];);out geom;"))
        assertEquals(q.queryPoints, q.text.substringAfter("way(around:").substringBefore(")").split(',').drop(1).size / 2)
    }

    @Test fun areasIncludeSplitMultipolygonAndIsland() {
        val json = """{"elements":[{"type":"relation","id":10,"tags":{"natural":"water","type":"multipolygon"},"members":[
          {"type":"way","role":"outer","geometry":[{"lat":48.001,"lon":11.002},{"lat":47.999,"lon":11.002},{"lat":47.999,"lon":10.999}]},
          {"type":"way","role":"outer","geometry":[{"lat":48.001,"lon":11.002},{"lat":48.001,"lon":10.999},{"lat":47.999,"lon":10.999}]},
          {"type":"way","role":"inner","geometry":[{"lat":48.0001,"lon":11.0001},{"lat":48.0001,"lon":11.0003},{"lat":48.0003,"lon":11.0003},{"lat":48.0003,"lon":11.0001},{"lat":48.0001,"lon":11.0001}]}
        ]}]}"""
        val ways = OverpassQuery.parse(json)
        assertEquals(2, ways.single().areaRings.size)
        val built = MapBuilder.build(route, ways, 300.0)
        assertEquals("MAP3", String(built.bytes.copyOfRange(0, 4)))
        val area = MapFile.decode(built.bytes).waterAreas.single()
        assertEquals(2, area.rings.size)
        assertTrue(area.rings.all { it.size >= 3 })
    }

    @Test fun areaContainingEntireCorridorIsClippedAndRetained() {
        val ring = listOf(ll(-10000.0, -10000.0), ll(10000.0, -10000.0), ll(10000.0, 10000.0), ll(-10000.0, 10000.0), ll(-10000.0, -10000.0))
        val built = MapBuilder.build(route, listOf(OsmWay(1, "", emptyList(), areaRings = listOf(ring))), 300.0)
        val points = MapFile.decode(built.bytes).waterAreas.single().rings.single()
        assertEquals(4, points.size)
        assertTrue(points.all { it[0] in -1400..1400 && it[1] in -400..400 })
    }

    @Test fun oversizedMapRetainsCompleteWaterBodies() {
        val shell = (0 until 400).map { ll(it * 3.0, if (it % 2 == 0) 200.0 else 220.0) } +
            listOf(ll(1197.0, -200.0), ll(0.0, -200.0), ll(0.0, 200.0))
        val island = listOf(ll(30.0, -30.0), ll(100.0, -30.0), ll(100.0, 30.0), ll(30.0, 30.0), ll(30.0, -30.0))
        val ways = (0 until 460).map { OsmWay(it.toLong(), "", emptyList(), areaRings = listOf(shell, island)) }
        val built = MapBuilder.build(route, ways, 300.0)
        val areas = MapFile.decode(built.bytes).waterAreas
        assertFalse(built.droppedWater)
        assertTrue(built.overBudget)
        assertEquals(ways.size, areas.size)
        assertTrue(areas.all { it.rings.size == 2 })
        val withoutAreas = MapFile.filter(built.bytes, MapLayers(waterAreas = false))
        assertFalse(withoutAreas.overBudget)
        assertTrue(MapFile.decode(withoutAreas.bytes).waterAreas.isEmpty())
    }

    @Test fun queryParse() {
        val json = """{"version":0.6,"elements":[
          {"type":"way","id":1,"tags":{"highway":"residential","name":"A"},"geometry":[{"lat":48.0,"lon":11.0},{"lat":48.001,"lon":11.001}]},
          {"type":"node","id":2,"lat":1,"lon":1},
          {"type":"way","id":3,"tags":{"building":"yes"},"geometry":[{"lat":48.0,"lon":11.0},{"lat":48.001,"lon":11.001}]},
          {"type":"way","id":4,"tags":{"highway":"footway"},"geometry":[{"lat":48.0,"lon":11.0}]},
          {"type":"way","id":5,"tags":{"highway":"path"},"geometry":[{"lat":48.0,"lon":11.0},{"lat":48.0,"lon":11.002}]},
          {"type":"way","id":6,"tags":{"waterway":"river"},"geometry":[{"lat":48.0,"lon":11.0},{"lat":48.0,"lon":11.002}]}]}"""
        val ways = OverpassQuery.parse(json)
        assertEquals(listOf(1L, 5L, 6L), ways.map { it.id })
        assertEquals("river", ways[2].waterway)
        assertEquals("residential", ways[0].highway)
        assertEquals(11.001, ways[0].points[1].lon, 1e-9)
    }

    @Test fun waterwaysRoundTripAndOldFormat() {
        val points = listOf(ll(0.0, 40.0), ll(1000.0, 40.0))
        val river = OsmWay(7, "", points, "river")
        val stream = OsmWay(8, "", points, "stream")
        val dual = OsmWay(9, "residential", points, "canal")
        val m = MapBuilder.build(route, listOf(river, stream, dual), 300.0)
        assertEquals("MAP2", String(m.bytes.copyOfRange(0, 4)))
        val d = MapFile.decode(m.bytes)
        assertEquals(listOf(0, 1, 0), d.waterways.map { it.cls })
        assertEquals(1, d.roadCount)
        d.waterways.forEach { assertSegs(it.points) }
        val old = MapBuilder.build(route, listOf(way(1, "primary", 0.0 to 50.0, 1000.0 to 50.0)), 300.0)
        assertEquals("MAP1", String(old.bytes.copyOfRange(0, 4)))
        assertTrue(MapFile.decode(old.bytes).waterways.isEmpty())
    }

    @Test fun oversizedMapKeepsWaterAndRoadsUntilUserChooses() {
        val zig = (0 until 200).map { ll(it * 10.0, 60.0 + if (it % 2 == 0) 0.0 else 20.0) }
        val waters = (0 until 800).map { OsmWay(it.toLong(), "", zig, "river") }
        val road = way(1000, "footway", 0.0 to 30.0, 1500.0 to 30.0)
        val m = MapBuilder.build(route, waters + road, 300.0)
        assertFalse(m.droppedWater)
        assertTrue(m.droppedClasses.isEmpty())
        assertEquals(1, MapFile.decode(m.bytes).roadCount)
        assertTrue(m.overBudget)
        val decoded = MapFile.decode(m.bytes)
        assertTrue(decoded.waterways.isNotEmpty())
        val filtered = MapFile.filter(m.bytes, MapLayers(waterways = false))
        assertFalse(filtered.overBudget)
        assertTrue(MapFile.decode(filtered.bytes).waterways.isEmpty())
        assertEquals(decoded.route.map { it.toList() }, MapFile.decode(filtered.bytes).route.map { it.toList() })
    }

    @Test fun classMapping() {
        assertEquals(0, MapFile.roadClass("motorway_link"))
        assertEquals(0, MapFile.roadClass("primary"))
        assertEquals(1, MapFile.roadClass("tertiary_link"))
        assertEquals(2, MapFile.roadClass("service"))
        assertEquals(3, MapFile.roadClass("track"))
        for (h in listOf("steps", "construction", "proposed", "platform", "bus_guideway", "raceway", "corridor")) {
            assertEquals(null, MapFile.roadClass(h))
        }
    }

    private fun check(m: BuiltMap, d: DecodedMap) {
        assertEquals(m.bytes.size <= MapFile.BUDGET_BYTES, !m.overBudget)
        assertEquals(m.roadCount, d.roadCount)
        assertEquals(d.roads.size, d.roadCount)
        assertEquals(m.routePointCount, d.route.size)
        for (r in d.roads) {
            assertTrue(r.points.size in 2..255)
            assertTrue(r.cls in 0..3)
            assertSegs(r.points)
        }
        assertSegs(d.route)
    }

    @Test fun shortRouteKeepsScaleOneAndCentresTheOrigin() {
        val built = MapBuilder.build(route, emptyList(), 300.0)
        val d = MapFile.decode(built.bytes)
        assertEquals(1, d.scaleM)
        assertEquals("MAP1", String(built.bytes.copyOfRange(0, 4)))
        // The origin is the middle of the route, not its first point.
        assertTrue(d.route.first()[0] in -1005..-995 && d.route.last()[0] in 995..1005)
        val mid = frame.toLatLon(Pt(1000.0, 0.0))
        assertEquals(mid.lat, d.originLatE7 / 1e7, 1e-6); assertEquals(mid.lon, d.originLonE7 / 1e7, 1e-6)
    }

    @Test fun longRouteUsesScaleAndRoundTrips() {
        val far = listOf(ll(0.0, 0.0), ll(100000.0, 0.0), ll(100000.0, 40000.0))
        val way = way(1, "primary", 50000.0 to 50.0, 52000.0 to 50.0)
        val built = MapBuilder.build(far, listOf(way), 300.0)
        assertEquals("MAP4", String(built.bytes.copyOfRange(0, 4)))
        val d = MapFile.decode(built.bytes)
        assertEquals(2, d.scaleM)                              // 50 km each way from the centre
        assertTrue(d.route.all { it[0] % 2 == 0 && it[1] % 2 == 0 })
        assertTrue(d.route.first()[0] < -49000 && d.route.maxOf { it[0] } > 49000)
        assertTrue(d.route.maxOf { it[0] } <= 65534 && d.route.minOf { it[0] } >= -65534)
        for (i in 1 until d.route.size) for (c in 0..1) assertTrue(Math.abs(d.route[i][c] - d.route[i - 1][c]) <= 128)
        assertEquals(1, d.roadCount)
        val expectedLen = Geo.length(far.map { frame.toLocal(it) })
        assertEquals(expectedLen, d.routeLengthM.toDouble(), expectedLen * 0.01)
        val back = MapFile.filter(built.bytes, MapLayers())
        assertEquals(built.bytes.toList(), back.bytes.toList())      // scale survives a re-encode
        val noRoads = MapFile.decode(MapFile.filter(built.bytes, MapLayers(roadClasses = emptySet())).bytes)
        assertEquals(2, noRoads.scaleM); assertEquals(d.route.map { it.toList() }, noRoads.route.map { it.toList() })
    }

    @Test fun routeNearTheLargestReachUsesScaleEightAndKeepsSegmentsShort() {
        val far = listOf(ll(-250000.0, -120000.0), ll(0.0, 130000.0), ll(250000.0, -120000.0))      // diagonals: the cut at 127 - 8 m per axis
        val d = MapFile.decode(MapBuilder.build(far, emptyList(), 300.0).bytes)
        assertEquals(8, d.scaleM)
        assertTrue(d.route.all { it[0] % 8 == 0 && it[1] % 8 == 0 })
        assertTrue(d.route.maxOf { Math.abs(it[0]) } <= 8 * 32767 && d.route.maxOf { Math.abs(it[1]) } <= 8 * 32767)
        for (i in 1 until d.route.size) for (c in 0..1) assertTrue(Math.abs(d.route[i][c] - d.route[i - 1][c]) <= 128)
        val expectedLen = Geo.length(far.map { frame.toLocal(it) })
        assertEquals(expectedLen, d.routeLengthM.toDouble(), expectedLen * 0.01)
    }

    @Test fun decoderRejectsNonzeroReservedField() {
        val bytes = MapBuilder.build(listOf(ll(0.0, 0.0), ll(100000.0, 0.0)), emptyList(), 300.0).bytes.copyOf()
        MapFile.decode(bytes)
        bytes[26] = 1
        try { MapFile.decode(bytes); fail() } catch (_: IllegalArgumentException) {}
    }

    @Test fun routeBeyondMaximumScaleIsRefused() {
        val huge = listOf(ll(0.0, 0.0), ll(600000.0, 0.0))
        try { MapBuilder.build(huge, emptyList(), 300.0); fail() } catch (_: MapTooLargeException) {}
    }

    private fun assertSegs(p: List<IntArray>) {
        for (i in 1 until p.size) {
            for (c in 0..1) assertTrue(p[i][c] in -32768..32767)
            assertTrue(Math.hypot((p[i][0] - p[i - 1][0]).toDouble(), (p[i][1] - p[i - 1][1]).toDouble()) <= 128.0)
        }
    }

    @Test fun buildRoundTrip() {
        val ways = listOf(
            way(1, "primary", 0.0 to 50.0, 1000.0 to 50.0, 2000.0 to 60.0),
            way(2, "steps", 0.0 to 20.0, 500.0 to 20.0),
            way(3, "residential", 500.0 to -2000.0, 500.0 to 0.0, 500.0 to 2000.0),   // crosses corridor
            way(4, "footway", 0.0 to 5000.0, 1000.0 to 5000.0),                         // far away
            way(5, "cycleway_nonsense_but_excluded", 0.0 to 10.0, 100.0 to 10.0),
            way(6, "path", 0.0 to 100.0, 1.0 to 100.0, 400.0 to 100.0),
        )
        val m = MapBuilder.build(route, ways, 300.0)
        val d = MapFile.decode(m.bytes)
        check(m, d)
        assertEquals(listOf(0, 2, 3), d.roads.map { it.cls })
        assertTrue(m.droppedClasses.isEmpty())
        assertEquals(m.routeLengthM, d.routeLengthM)
        assertEquals(2000L, d.routeLengthM)
        assertEquals(480000000, d.originLatE7)
        assertEquals(frame.toLatLon(Pt(1000.0, 0.0)).lon, d.originLonE7 / 1e7, 1e-6)    // the middle of the route, 1000 m east of its start
        // Crossing road is clipped to within width + 100 m of the route.
        val res = d.roads[1]
        assertTrue(res.points.all { Math.abs(it[1]) <= 405 })
        assertTrue(res.points.any { it[1] > 300 })
        assertEquals(-1000.0, d.route.first()[0].toDouble(), 1.0); assertEquals(0, d.route.first()[1])
        assertEquals(1000.0, d.route.last()[0].toDouble(), 1.0)
        assertEquals(MapFile.HEADER_BYTES + d.roads.sumOf { 2 + 4 * it.points.size } + 4 * d.route.size, m.bytes.size)
    }

    @Test fun splitsAt255Points() {
        // Zig-zag 600 points of 10 m, kept by simplification.
        val zig = (0 until 600).map { (it * 3.0) to (if (it % 2 == 0) 40.0 else 60.0) }.toTypedArray()
        val m = MapBuilder.build(route, listOf(way(1, "secondary", *zig)), 300.0)
        val d = MapFile.decode(m.bytes)
        check(m, d)
        assertTrue(d.roads.size >= 3)
        assertTrue(d.roads.all { it.points.size <= 255 })
        // Chunks join up.
        for (i in 1 until d.roads.size) assertEquals(d.roads[i - 1].points.last().toList(), d.roads[i].points.first().toList())
    }

    @Test fun oversizedMapKeepsAllRoadClassesUntilUserChooses() {
        val ways = ArrayList<OsmWay>()
        for (k in 0 until 800) {
            val zig = (0 until 200).map { (it * 10.0) to (60.0 + k % 100 + (if (it % 2 == 0) 0.0 else 20.0)) }.toTypedArray()
            ways.add(way(k.toLong(), "footway", *zig))
        }
        for (k in 0 until 5) ways.add(way(1000L + k, "residential", 0.0 to 30.0 + k, 1500.0 to 30.0 + k))
        val m = MapBuilder.build(route, ways, 300.0)
        val d = MapFile.decode(m.bytes)
        check(m, d)
        assertTrue(m.droppedClasses.isEmpty())
        assertTrue(m.overBudget)
        assertEquals(setOf(2, 3), d.roads.map { it.cls }.toSet())
        val filtered = MapFile.filter(m.bytes, MapLayers(roadClasses = setOf(2)))
        assertFalse(filtered.overBudget)
        assertTrue(MapFile.decode(filtered.bytes).roads.all { it.cls == 2 })
        assertEquals(5, filtered.roadCount)
        assertTrue(MapFile.filter(m.bytes, MapLayers()).bytes.contentEquals(m.bytes))
    }

    @Test fun retainsMinorRoadsAboveOldBudget() {
        val zig = (0 until 200).map { (it * 10.0) to (60.0 + if (it % 2 == 0) 0.0 else 20.0) }.toTypedArray()
        val ways = (0 until 160).map { way(it.toLong(), if (it % 2 == 0) "footway" else "residential", *zig) }
        val m = MapBuilder.build(route, ways, 300.0)
        val decoded = MapFile.decode(m.bytes)
        assertTrue(m.bytes.size > 96 * 1024)
        assertTrue(m.bytes.size < MapFile.BUDGET_BYTES)
        assertTrue(m.droppedClasses.isEmpty())
        assertEquals(setOf(2, 3), decoded.roads.map { it.cls }.toSet())
    }

    @Test fun oversizedMapKeepsMultipleClasses() {
        val ways = ArrayList<OsmWay>()
        for (k in 0 until 800) {
            val zig = (0 until 200).map { (it * 10.0) to (60.0 + k % 100 + (if (it % 2 == 0) 0.0 else 20.0)) }.toTypedArray()
            ways.add(way(k.toLong(), if (k % 2 == 0) "residential" else "footway", *zig))
        }
        ways.add(way(9999, "motorway", 0.0 to 20.0, 1900.0 to 20.0))
        val m = MapBuilder.build(route, ways, 300.0)
        val d = MapFile.decode(m.bytes)
        check(m, d)
        assertTrue(m.droppedClasses.isEmpty())
        assertTrue(m.overBudget)
        assertEquals(setOf(0, 2, 3), d.roads.map { it.cls }.toSet())
        assertTrue(d.roads.any { it.cls == 0 })
    }
}
