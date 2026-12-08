package dev.fit3.home.map

import kotlin.math.PI
import kotlin.math.asin
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.sin
import kotlin.math.sqrt

data class LatLon(val lat: Double, val lon: Double)

/** Point in the local frame, metres, x east, y north. */
data class Pt(val x: Double, val y: Double)

/** Local equirectangular frame centred on [origin]; fine at corridor scale. */
class LocalFrame(val origin: LatLon) {
    private val kLat = Geo.EARTH_RADIUS_M * PI / 180.0
    private val kLon = kLat * cos(origin.lat * PI / 180.0)

    fun toLocal(p: LatLon): Pt = Pt((p.lon - origin.lon) * kLon, (p.lat - origin.lat) * kLat)
    fun toLatLon(p: Pt): LatLon = LatLon(origin.lat + p.y / kLat, origin.lon + p.x / kLon)
}

/** Result of projecting a point on a segment: parameter t in [0,1], projected point and distance. */
data class SegProjection(val t: Double, val x: Double, val y: Double, val dist: Double)

object Geo {
    const val EARTH_RADIUS_M = 6371008.8

    fun haversine(a: LatLon, b: LatLon): Double {
        val p1 = a.lat * PI / 180.0
        val p2 = b.lat * PI / 180.0
        val dp = p2 - p1
        val dl = (b.lon - a.lon) * PI / 180.0
        val h = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2)
        return 2 * EARTH_RADIUS_M * asin(sqrt(h.coerceIn(0.0, 1.0)))
    }

    fun dist(a: Pt, b: Pt): Double = hypot(b.x - a.x, b.y - a.y)

    /** Project [p] on segment a-b with t clamped to [tMin, tMax] (default the whole segment). */
    fun project(p: Pt, a: Pt, b: Pt, tMin: Double = 0.0, tMax: Double = 1.0): SegProjection {
        val dx = b.x - a.x
        val dy = b.y - a.y
        val len2 = dx * dx + dy * dy
        val t = if (len2 == 0.0) tMin else (((p.x - a.x) * dx + (p.y - a.y) * dy) / len2).coerceIn(tMin, tMax)
        val x = a.x + t * dx
        val y = a.y + t * dy
        return SegProjection(t, x, y, hypot(p.x - x, p.y - y))
    }

    fun distToSegment(p: Pt, a: Pt, b: Pt): Double = project(p, a, b).dist

    fun length(pts: List<Pt>): Double {
        var s = 0.0
        for (i in 1 until pts.size) s += dist(pts[i - 1], pts[i])
        return s
    }
}
