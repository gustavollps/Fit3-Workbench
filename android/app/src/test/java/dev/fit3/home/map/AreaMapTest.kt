package dev.fit3.home.map

import org.junit.Assert.*
import org.junit.Test

class AreaMapTest {
    private val bounds = MapBounds(47.995, 10.995, 48.005, 11.005)
    private val frame = LocalFrame(bounds.center)
    private fun ll(x: Double, y: Double) = frame.toLatLon(Pt(x, y))

    @Test fun queryAndValidation() {
        val query = OverpassQuery.buildArea(bounds).text
        assertTrue(query.contains("way(47.9950000,10.9950000,48.0050000,11.0050000)[\"highway\"]"))
        assertTrue(query.contains("relation(47.9950000,10.9950000,48.0050000,11.0050000)[\"natural\"=\"water\"]"))
        for (bad in listOf({ MapBounds(0.0, 179.0, 1.0, -179.0) }, { MapBounds(0.0, 0.0, 1.0, 1.0) }, { MapBounds(Double.NaN, 0.0, 1.0, 1.0) })) {
            try { bad(); fail("invalid bounds accepted") } catch (_: IllegalArgumentException) { }
        }
    }

    @Test fun crossingRoadAndWaterAreaAreClippedWithoutRoute() {
        val ring = listOf(ll(-2000.0, -2000.0), ll(2000.0, -2000.0), ll(2000.0, 2000.0), ll(-2000.0, 2000.0), ll(-2000.0, -2000.0))
        val road = OsmWay(1, "residential", listOf(ll(-2000.0, 0.0), ll(2000.0, 0.0)))
        val water = OsmWay(2, "", emptyList(), areaRings = listOf(ring))
        val map = MapBuilder.buildArea(bounds, listOf(road, water))
        val decoded = MapFile.decode(map.bytes)
        assertEquals(0, decoded.routePointCount)
        assertEquals(0L, decoded.routeLengthM)
        assertEquals(1, decoded.roads.size)
        assertEquals(1, decoded.waterAreas.size)
        assertTrue(decoded.roads.single().points.first()[0] < -300)
        assertTrue(decoded.roads.single().points.last()[0] > 300)
        assertTrue(decoded.roads.single().points.all { it[0] in -400..400 && it[1] == 0 })
        assertTrue(decoded.waterAreas.single().rings.single().all { it[0] in -400..400 && it[1] in -557..557 })
        assertTrue(map.bytes.size <= MapFile.BUDGET_BYTES)
    }
}
