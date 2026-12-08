package dev.fit3.home.map

import kotlin.math.abs
import kotlin.math.roundToInt

data class Fix(val lat: Double, val lon: Double, val accuracyM: Double = 0.0)

data class Progress(
    val alongM: Double,
    val totalM: Double,
    val remainingM: Double,
    val percent: Int,
    val offRouteM: Double,
    /** Nearest route point, local metres. */
    val nearestX: Double,
    val nearestY: Double,
    val nearest: LatLon,
)

class ProgressConfig(
    val windowBackM: Double = 200.0,
    val windowForwardM: Double = 1000.0,
    val maxAccuracyM: Double = 50.0,
    val offRouteThresholdM: Double = 100.0,
    val lostFixes: Int = 5,
)

/**
 * Tracks progress along a route. All state lives in this object; [update] is deterministic.
 * The local frame origin is the first route point. A first fix in an ambiguous place
 * (out-and-back) resolves to the earliest equally-near position.
 */
class RouteProgress(route: List<LatLon>, private val config: ProgressConfig = ProgressConfig()) {
    val frame = LocalFrame(route.first())
    private val pts: List<Pt>
    private val cum: DoubleArray
    val totalM: Double

    private var lastAlong: Double? = null
    private var farCount = 0

    /** Last accepted result, or null before the first accepted fix. */
    var last: Progress? = null
        private set

    init {
        require(route.size >= 2) { "route needs at least 2 points" }
        val local = ArrayList<Pt>(route.size)
        for (p in route) {
            val q = frame.toLocal(p)
            if (local.isEmpty() || Geo.dist(local.last(), q) > 0.0) local.add(q)
        }
        require(local.size >= 2) { "route has zero length" }
        pts = local
        cum = DoubleArray(pts.size)
        for (i in 1 until pts.size) cum[i] = cum[i - 1] + Geo.dist(pts[i - 1], pts[i])
        totalM = cum.last()
    }

    private class Match(val along: Double, val dist: Double, val x: Double, val y: Double)

    private fun search(p: Pt, lo: Double, hi: Double, ref: Double?): Match? {
        val cands = ArrayList<Match>()
        for (i in 0 until pts.size - 1) {
            val s0 = cum[i]
            val s1 = cum[i + 1]
            if (s1 < lo || s0 > hi) continue
            val len = s1 - s0
            val tMin = if (lo > s0) (lo - s0) / len else 0.0
            val tMax = if (hi < s1) (hi - s0) / len else 1.0
            val pr = Geo.project(p, pts[i], pts[i + 1], tMin, tMax)
            cands.add(Match(s0 + pr.t * len, pr.dist, pr.x, pr.y))
        }
        if (cands.isEmpty()) return null
        val minDist = cands.minOf { it.dist }
        val near = cands.filter { it.dist <= minDist + TIE_M }
        if (ref == null) return near.minByOrNull { it.dist + it.along * 1e-9 } // first fix: nearest, earliest on ties
        // Among near-equal matches (out-and-back overlap) prefer the one ahead of the last position,
        // then the closest behind it.
        return near.minByOrNull {
            val d = it.along - ref
            if (d >= -10.0) d else 1e6 - d
        }
    }

    /** Returns the new progress, or null when the fix is rejected for poor accuracy (state unchanged). */
    fun update(fix: Fix): Progress? {
        if (!fix.lat.isFinite() || fix.lat !in -90.0..90.0 || !fix.lon.isFinite() || fix.lon !in -180.0..180.0 ||
            !fix.accuracyM.isFinite() || fix.accuracyM < 0 || fix.accuracyM > config.maxAccuracyM) return null
        val p = frame.toLocal(LatLon(fix.lat, fix.lon))
        val prev = lastAlong
        var m: Match
        if (prev == null) {
            m = search(p, Double.NEGATIVE_INFINITY, Double.POSITIVE_INFINITY, null)!!
            farCount = 0
        } else {
            m = search(p, prev - config.windowBackM, prev + config.windowForwardM, prev)
                ?: search(p, Double.NEGATIVE_INFINITY, Double.POSITIVE_INFINITY, prev)!!
            if (m.dist > config.offRouteThresholdM) farCount++ else farCount = 0
            if (farCount >= config.lostFixes) {
                val g = search(p, Double.NEGATIVE_INFINITY, Double.POSITIVE_INFINITY, prev)!!
                if (g.dist <= config.offRouteThresholdM) {
                    m = g
                    farCount = 0
                }
            }
        }
        // An off-route match must not drag the window along the route.
        if (m.dist <= config.offRouteThresholdM) lastAlong = m.along
        val along = m.along.coerceIn(0.0, totalM)
        val pct = (along / totalM * 100.0).roundToInt().coerceIn(0, 100)
        val res = Progress(
            alongM = along, totalM = totalM, remainingM = totalM - along, percent = pct,
            offRouteM = m.dist, nearestX = m.x, nearestY = m.y, nearest = frame.toLatLon(Pt(m.x, m.y)),
        )
        last = res
        return res
    }

    private companion object { const val TIE_M = 8.0 }
}
