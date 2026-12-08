package dev.fit3.home.map

import org.json.JSONObject
import java.util.Locale

data class OsmWay(val id: Long, val highway: String, val points: List<LatLon>, val waterway: String = "", val areaRings: List<List<LatLon>> = emptyList())

/** A small, non-antimeridian rectangle. */
data class MapBounds(val south: Double, val west: Double, val north: Double, val east: Double) {
    init {
        require(listOf(south, west, north, east).all { it.isFinite() }) { "Invalid map bounds" }
        require(south >= -85 && north <= 85 && west >= -180 && east <= 180 && south < north && west < east) { "Invalid map bounds" }
        val f = LocalFrame(LatLon((south + north) / 2, (west + east) / 2))
        val a = f.toLocal(LatLon(south, west)); val b = f.toLocal(LatLon(north, east))
        require(b.x - a.x <= 20000 && b.y - a.y <= 20000) { "Area must be at most 20 km wide and tall" }
    }
    val center get() = LatLon((south + north) / 2, (west + east) / 2)
}

class OverpassRequest(val text: String, val radiusM: Double, val queryPoints: Int)

object OverpassQuery {
    const val MAX_POINTS = 150
    const val TIMEOUT_S = 60

    /** Fetch roads and linear waterways together in the same corridor. */
    fun build(route: List<LatLon>, corridorWidthM: Double): OverpassRequest {
        require(route.size >= 2) { "route needs at least 2 points" }
        val frame = LocalFrame(route.first())
        val local = route.map { frame.toLocal(it) }
        var tol = 5.0
        var simp = Simplify.douglasPeucker(local, tol)
        while (simp.size > MAX_POINTS) {
            tol *= 1.5
            simp = Simplify.douglasPeucker(local, tol)
        }
        val radius = Math.ceil(corridorWidthM + tol).toInt()
        val sb = StringBuilder()
        sb.append("[out:json][timeout:").append(TIMEOUT_S).append("];(way(around:").append(radius)
        for (p in simp) {
            val ll = frame.toLatLon(p)
            sb.append(',').append(String.format(Locale.ROOT, "%.6f,%.6f", ll.lat, ll.lon))
        }
        sb.append(")[\"highway\"];way(around:").append(radius)
        for (p in simp) {
            val ll = frame.toLatLon(p)
            sb.append(',').append(String.format(Locale.ROOT, "%.6f,%.6f", ll.lat, ll.lon))
        }
        sb.append(")[\"waterway\"~\"^(river|stream|canal|drain|ditch)$\"];")
        for (kind in listOf("way", "relation")) {
            sb.append(kind).append("(around:").append(radius)
            for (p in simp) {
                val ll = frame.toLatLon(p)
                sb.append(',').append(String.format(Locale.ROOT, "%.6f,%.6f", ll.lat, ll.lon))
            }
            sb.append(")[\"natural\"=\"water\"];")
        }
        sb.append(");out geom;")
        return OverpassRequest(sb.toString(), radius.toDouble(), simp.size)
    }

    fun buildArea(bounds: MapBounds): OverpassRequest {
        val bbox = String.format(Locale.ROOT, "%.7f,%.7f,%.7f,%.7f", bounds.south, bounds.west, bounds.north, bounds.east)
        return OverpassRequest("[out:json][timeout:$TIMEOUT_S];(way($bbox)[\"highway\"];way($bbox)[\"waterway\"~\"^(river|stream|canal|drain|ditch)$\"];way($bbox)[\"natural\"=\"water\"];relation($bbox)[\"natural\"=\"water\"];);out geom;", 0.0, 0)
    }

    fun parse(json: String): List<OsmWay> {
        val root = JSONObject(json)
        val remark = root.optString("remark", "")
        if (remark.isNotEmpty()) throw org.json.JSONException("Overpass reported: $remark")
        val els = root.getJSONArray("elements")
        val out = ArrayList<OsmWay>()
        for (i in 0 until els.length()) {
            val e = els.getJSONObject(i)
            val type = e.optString("type")
            val isWaterArea = e.optJSONObject("tags")?.optString("natural") == "water"
            if (type == "relation" && isWaterArea) {
                val members = e.optJSONArray("members") ?: continue
                val outer = ArrayList<List<LatLon>>()
                val inner = ArrayList<List<LatLon>>()
                for (j in 0 until members.length()) {
                    val m = members.getJSONObject(j)
                    if (m.optString("type") != "way") continue
                    val pts = geometry(m.optJSONArray("geometry"))
                    if (pts.size >= 2) (if (m.optString("role") == "inner") inner else outer).add(pts)
                }
                val holes = stitch(inner)
                for (shell in stitch(outer)) {
                    out.add(OsmWay(e.optLong("id"), "", emptyList(), areaRings = listOf(shell) + holes.filter { contains(shell, it.first()) }))
                }
                continue
            }
            if (type != "way") continue
            val hw = e.optJSONObject("tags")?.optString("highway", "") ?: ""
            val water = e.optJSONObject("tags")?.optString("waterway", "") ?: ""
            val pts = geometry(e.optJSONArray("geometry"))
            if (isWaterArea && pts.size >= 4 && pts.first() == pts.last())
                out.add(OsmWay(e.optLong("id"), hw, pts, water, listOf(pts)))
            else if ((hw.isNotEmpty() || water.isNotEmpty()) && pts.size >= 2)
                out.add(OsmWay(e.optLong("id"), hw, pts, water))
        }
        return out
    }

    private fun geometry(g: org.json.JSONArray?): List<LatLon> {
        if (g == null) return emptyList()
        val result = ArrayList<LatLon>()
        for (i in 0 until g.length()) {
            val n = g.optJSONObject(i) ?: return emptyList()
            result.add(LatLon(n.getDouble("lat"), n.getDouble("lon")))
        }
        return result
    }

    // Multipolygon ways can arrive out of order and in either direction.
    private fun stitch(parts: List<List<LatLon>>): List<List<LatLon>> {
        val remaining = parts.map { it.toMutableList() }.toMutableList()
        val rings = ArrayList<List<LatLon>>()
        while (remaining.isNotEmpty()) {
            val ring = remaining.removeAt(0)
            while (ring.first() != ring.last()) {
                val i = remaining.indexOfFirst { it.first() == ring.last() || it.last() == ring.last() || it.first() == ring.first() || it.last() == ring.first() }
                if (i < 0) break
                var part = remaining.removeAt(i)
                if (part.first() == ring.last()) ring.addAll(part.drop(1))
                else if (part.last() == ring.last()) ring.addAll(part.asReversed().drop(1))
                else {
                    if (part.first() == ring.first()) part = part.asReversed().toMutableList()
                    ring.addAll(0, part.dropLast(1))
                }
            }
            if (ring.size >= 4 && ring.first() == ring.last()) rings.add(ring)
        }
        return rings
    }

    private fun contains(ring: List<LatLon>, p: LatLon): Boolean {
        var inside = false
        for (i in 1 until ring.size) {
            val a = ring[i - 1]; val b = ring[i]
            if ((a.lat > p.lat) != (b.lat > p.lat) && p.lon < (b.lon - a.lon) * (p.lat - a.lat) / (b.lat - a.lat) + a.lon) inside = !inside
        }
        return inside
    }
}
