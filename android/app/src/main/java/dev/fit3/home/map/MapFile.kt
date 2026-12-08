package dev.fit3.home.map

import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.roundToInt

class MapTooLargeException(message: String) : Exception(message)

/** Explicit user choices; the route, if present, is always kept. */
data class MapLayers(val roadClasses: Set<Int> = setOf(0, 1, 2, 3), val waterways: Boolean = true, val waterAreas: Boolean = true)

class BuiltMap(
    val bytes: ByteArray,
    val roadCount: Int,
    val routePointCount: Int,
    val routeLengthM: Long,
    /** Reports omitted road classes; the builder keeps every selected layer. */
    val droppedClasses: List<Int>,
    /** True if the selected map exceeds the band's transfer budget. */
    val overBudget: Boolean,
    val droppedWater: Boolean = false,
)

class DecodedMap(
    val roadCount: Int,
    val routePointCount: Int,
    val routeLengthM: Long,
    val originLatE7: Int,
    val originLonE7: Int,
    val roads: List<Road>,
    val route: List<IntArray>,
    val waterways: List<Road> = emptyList(),
    val waterAreas: List<Area> = emptyList(),
    /** Metres per stored unit (MAP4). Every coordinate above is already in metres, so consumers never see the scale. */
    val scaleM: Int = 1,
) {
    class Road(val cls: Int, val points: List<IntArray>)
    class Area(val rings: List<List<IntArray>>)
}

object MapFile {
    const val BUDGET_BYTES = 512 * 1024
    /** Companion-only working source cap; never sent to the band. */
    const val SOURCE_MAX_BYTES = 2 * 1024 * 1024
    const val MAX_SEGMENT_M = 128.0
    const val MAX_RECORD_POINTS = 255
    const val HEADER_BYTES = 20
    const val HEADER2_BYTES = 22
    const val HEADER3_BYTES = 24
    /** MAP4: the MAP3 header, then u16 metres per unit and a zero u16. Only written when the scale is above 1. */
    const val HEADER4_BYTES = 28
    /** Largest metres-per-unit the builder will pick: 8 m units reach 262 km from the origin. */
    const val MAX_SCALE = 8
    /** Cut length at scale 1; see [cutM]. */
    const val SIMPLIFY_M = 3.0
    const val CLIP_MARGIN_M = 100.0
    private const val RANGE = 32767

    /** Farthest point (metres from the origin) a file of this scale can hold. */
    fun rangeM(scale: Int): Double = RANGE.toDouble() * scale

    /** Smallest scale that holds [extentM] metres each way from the origin; throws beyond [MAX_SCALE]. */
    fun scaleFor(extentM: Double): Int {
        val s = kotlin.math.ceil(extentM / RANGE).toInt().coerceAtLeast(1)
        if (s > MAX_SCALE) throw MapTooLargeException("map is more than ${(RANGE * MAX_SCALE / 1000)} km from its centre; it does not fit the file format")
        return s
    }

    /** Cut length for a scale. Rounding moves each end by up to scale/2 per axis, so a segment can grow by [scale] metres; the band rejects more than 128 m. */
    fun cutM(scale: Int): Double = 127.0 - scale

    fun magicFor(scale: Int, water: Boolean, areas: Boolean): String =
        if (scale > 1) "MAP4" else if (areas) "MAP3" else if (water) "MAP2" else "MAP1"

    fun headerBytes(magic: String): Int = when (magic) { "MAP4" -> HEADER4_BYTES; "MAP3" -> HEADER3_BYTES; "MAP2" -> HEADER2_BYTES; else -> HEADER_BYTES }

    /** The header for [magic]; the caller writes the records next. */
    fun putHeader(b: ByteBuffer, magic: String, roads: Int, routePoints: Int, lengthM: Long, latE7: Int, lonE7: Int, water: Int, rings: Int, scale: Int) {
        b.put(magic.toByteArray(Charsets.US_ASCII))
        b.putShort(roads.toShort()); b.putShort(routePoints.toShort()); b.putInt(lengthM.toInt())
        b.putInt(latE7); b.putInt(lonE7)
        if (magic != "MAP1") b.putShort(water.toShort())
        if (magic == "MAP3" || magic == "MAP4") b.putShort(rings.toShort())
        if (magic == "MAP4") { b.putShort(scale.toShort()); b.putShort(0) }
    }

    /** Road class byte for an OSM highway value, or null if the way is excluded. */
    fun roadClass(highway: String): Int? = when (highway.removeSuffix("_link")) {
        "motorway", "trunk", "primary" -> 0
        "secondary", "tertiary" -> 1
        "unclassified", "residential", "living_street", "service" -> 2
        "pedestrian", "cycleway", "footway", "path", "track" -> 3
        else -> null
    }
    fun waterClass(waterway: String): Int? = when (waterway) {
        "river", "canal" -> 0
        "stream", "drain", "ditch" -> 1
        else -> null
    }

    fun decode(bytes: ByteArray): DecodedMap {
        val b = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        val magic = ByteArray(4).also { b.get(it) }
        val version = String(magic, Charsets.US_ASCII)
        require(version == "MAP1" || version == "MAP2" || version == "MAP3" || version == "MAP4") { "bad magic" }
        val roadCount = b.short.toInt() and 0xFFFF
        val routeCount = b.short.toInt() and 0xFFFF
        val len = b.int.toLong() and 0xFFFFFFFFL
        val lat = b.int
        val lon = b.int
        val waterCount = if (version != "MAP1") b.short.toInt() and 0xFFFF else 0
        val ringCount = if (version == "MAP3" || version == "MAP4") b.short.toInt() and 0xFFFF else 0
        val scale = if (version == "MAP4") (b.short.toInt() and 0xFFFF).also { require(b.short.toInt() == 0) { "bad reserved" } } else 1
        require(scale in 1..MAX_SCALE) { "bad scale" }
        fun pt() = intArrayOf(b.short.toInt() * scale, b.short.toInt() * scale)
        val roads = ArrayList<DecodedMap.Road>()
        repeat(roadCount) {
            val cls = b.get().toInt() and 0xFF
            val n = b.get().toInt() and 0xFF
            roads.add(DecodedMap.Road(cls, List(n) { pt() }))
        }
        val waterways = ArrayList<DecodedMap.Road>()
        repeat(waterCount) {
            val cls = b.get().toInt() and 0xFF
            val n = b.get().toInt() and 0xFF
            waterways.add(DecodedMap.Road(cls, List(n) { pt() }))
        }
        val areas = ArrayList<MutableList<List<IntArray>>>()
        repeat(ringCount) {
            val role = b.get().toInt() and 0xff
            val n = b.short.toInt() and 0xffff
            require(role in 0..1 && n >= 3 && (role == 0 || areas.isNotEmpty())) { "invalid water ring" }
            val pts = List(n) { pt() }
            if (role == 0) areas.add(ArrayList())
            areas.last().add(pts)
        }
        val route = List(routeCount) { pt() }
        require(!b.hasRemaining()) { "trailing bytes" }
        return DecodedMap(roadCount, routeCount, len, lat, lon, roads, route, waterways, areas.map { DecodedMap.Area(it) }, scale)
    }

    /** Re-encode selected records from the complete downloaded source without clipping or simplifying again. */
    fun filter(sourceBytes: ByteArray, layers: MapLayers): BuiltMap {
        require(sourceBytes.size <= SOURCE_MAX_BYTES) { "Map source exceeds the preview limit" }
        require(layers.roadClasses.all { it in 0..3 }) { "Invalid road class" }
        val m = decode(sourceBytes)
        val roads = m.roads.filter { it.cls in layers.roadClasses }
        val water = if (layers.waterways) m.waterways else emptyList()
        val areas = if (layers.waterAreas) m.waterAreas else emptyList()
        val rings = areas.sumOf { it.rings.size }
        val sc = m.scaleM
        val magic = magicFor(sc, water.isNotEmpty(), areas.isNotEmpty())
        val size = headerBytes(magic) +
            (roads + water).sumOf { 2 + 4 * it.points.size } +
            areas.sumOf { area -> area.rings.sumOf { 3 + 4 * it.size } } + 4 * m.route.size
        val b = ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN)
        putHeader(b, magic, roads.size, m.route.size, m.routeLengthM, m.originLatE7, m.originLonE7, water.size, rings, sc)
        // Decoded coordinates are whole multiples of the scale, so this division is exact.
        fun put(p: IntArray) { b.putShort((p[0] / sc).toShort()); b.putShort((p[1] / sc).toShort()) }
        for (r in roads + water) {
            b.put(r.cls.toByte()); b.put(r.points.size.toByte())
            for (p in r.points) put(p)
        }
        for (area in areas) for ((i, ring) in area.rings.withIndex()) {
            b.put(if (i == 0) 0.toByte() else 1.toByte()); b.putShort(ring.size.toShort())
            for (p in ring) put(p)
        }
        for (p in m.route) put(p)
        return BuiltMap(b.array(), roads.size, m.route.size, m.routeLengthM, emptyList(), size > BUDGET_BYTES)
    }
}

/** Uniform grid over route segments for fast point-to-route distance. */
private class SegmentIndex(private val segs: List<Pair<Pt, Pt>>, private val cell: Double) {
    private val grid = HashMap<Long, MutableList<Int>>()

    private fun key(cx: Int, cy: Int): Long = (cx.toLong() shl 32) xor (cy.toLong() and 0xFFFFFFFFL)

    init {
        for ((i, s) in segs.withIndex()) {
            val x0 = Math.floor(minOf(s.first.x, s.second.x) / cell).toInt()
            val x1 = Math.floor(maxOf(s.first.x, s.second.x) / cell).toInt()
            val y0 = Math.floor(minOf(s.first.y, s.second.y) / cell).toInt()
            val y1 = Math.floor(maxOf(s.first.y, s.second.y) / cell).toInt()
            for (cx in x0..x1) for (cy in y0..y1) grid.getOrPut(key(cx, cy)) { ArrayList() }.add(i)
        }
    }

    /** True if some segment is within [r] (r <= cell) of [p]. */
    fun within(p: Pt, r: Double): Boolean {
        val cx = Math.floor(p.x / cell).toInt()
        val cy = Math.floor(p.y / cell).toInt()
        for (dx in -1..1) for (dy in -1..1) {
            val l = grid[key(cx + dx, cy + dy)] ?: continue
            for (i in l) if (Geo.distToSegment(p, segs[i].first, segs[i].second) <= r) return true
        }
        return false
    }
}

object MapBuilder {
    private class Rec(val cls: Int, val pts: List<IntArray>, val water: Boolean) { val bytes get() = 2 + 4 * pts.size }
    private class Area(val rings: List<List<IntArray>>) { val bytes get() = rings.sumOf { 3 + 4 * it.size } }

    fun build(route: List<LatLon>, ways: List<OsmWay>, corridorWidthM: Double): BuiltMap {
        require(route.size >= 2) { "route needs at least 2 points" }
        return buildInternal(centreOf(route), route, ways, corridorWidthM, null)
    }

    fun buildArea(bounds: MapBounds, ways: List<OsmWay>): BuiltMap =
        buildInternal(bounds.center, emptyList(), ways, 0.0, bounds)

    /** Middle of the route's bounding box, rounded to the e7 the header stores, so the frame is the same one the band and the position feed use. */
    private fun centreOf(route: List<LatLon>): LatLon {
        val f = LocalFrame(route.first())
        val p = route.map { f.toLocal(it) }
        val c = f.toLatLon(Pt((p.minOf { it.x } + p.maxOf { it.x }) / 2, (p.minOf { it.y } + p.maxOf { it.y }) / 2))
        return LatLon((c.lat * 1e7).roundToInt() / 1e7, (c.lon * 1e7).roundToInt() / 1e7)
    }

    private fun buildInternal(origin: LatLon, route: List<LatLon>, ways: List<OsmWay>, corridorWidthM: Double, bounds: MapBounds?): BuiltMap {
        val frame = LocalFrame(origin)
        val local = route.map { frame.toLocal(it) }
        val totalLen = Geo.length(local)
        val limit = corridorWidthM + MapFile.CLIP_MARGIN_M
        val sw = bounds?.let { frame.toLocal(LatLon(it.south, it.west)) }
        val ne = bounds?.let { frame.toLocal(LatLon(it.north, it.east)) }
        // Metres per stored unit: 1 up to 32 km from the origin, then the smallest that still fits.
        val extent = if (sw != null && ne != null) maxOf(Math.abs(sw.x), Math.abs(sw.y), Math.abs(ne.x), Math.abs(ne.y))
            else maxOf(local.maxOf { Math.abs(it.x) }, local.maxOf { Math.abs(it.y) }) + limit
        val scale = MapFile.scaleFor(extent)
        val range = MapFile.rangeM(scale)
        val cut = MapFile.cutM(scale)
        val routePts = if (bounds != null) emptyList() else toInts(Simplify.cutLong(Simplify.douglasPeucker(local, MapFile.SIMPLIFY_M), cut), scale)
        if (bounds == null && routePts.size < 2) throw MapTooLargeException("route collapses to fewer than 2 points")
        if (routePts.size > 0xFFFF) throw MapTooLargeException("route has too many points")
        val cutRoute = if (bounds == null) Simplify.cutLong(local, MapFile.MAX_SEGMENT_M) else emptyList()
        val segs = (1 until cutRoute.size).map { cutRoute[it - 1] to cutRoute[it] }
        val index = SegmentIndex(segs, limit.coerceAtLeast(1.0))
        val minX = (sw?.x ?: (local.minOf { it.x } - limit)).coerceAtLeast(-range)
        val maxX = (ne?.x ?: (local.maxOf { it.x } + limit)).coerceAtMost(range)
        val minY = (sw?.y ?: (local.minOf { it.y } - limit)).coerceAtLeast(-range)
        val maxY = (ne?.y ?: (local.maxOf { it.y } + limit)).coerceAtMost(range)
        val areas = ArrayList<Area>()
        for (way in ways) {
            if (way.areaRings.isEmpty()) continue
            val rings = way.areaRings.map { ring ->
                val clipped = clipRing(ring.map { frame.toLocal(it) }, minX, minY, maxX, maxY)
                if (clipped.size < 3) emptyList() else {
                    var tolerance = MapFile.SIMPLIFY_M
                    var simplified = Simplify.douglasPeucker(clipped + clipped.first(), tolerance).dropLast(1)
                    // Very detailed coastlines otherwise dominate the band's per-frame work.
                    while (simplified.size > 1024 && tolerance < 512.0) {
                        tolerance *= 2
                        simplified = Simplify.douglasPeucker(clipped + clipped.first(), tolerance).dropLast(1)
                    }
                    toInts(simplified, scale).let { if (it.size >= 3 && it.size <= 65535) it else emptyList() }
                }
            }
            if (rings.first().isNotEmpty()) areas.add(Area(listOf(rings.first()) + rings.drop(1).filter { it.isNotEmpty() }))
        }

        val recs = ArrayList<Rec>()
        for (w in ways) {
            val classes = listOfNotNull(MapFile.roadClass(w.highway)?.let { it to false }, MapFile.waterClass(w.waterway)?.let { it to true })
            if (classes.isEmpty()) continue
            val points = w.points.map { frame.toLocal(it) }
            val runs = if (bounds != null) clipLines(points, minX, minY, maxX, maxY) else {
                // Densify so crossing segments still yield points in the corridor.
                val wl = Simplify.cutLong(points, MapFile.MAX_SEGMENT_M)
                val inside = BooleanArray(wl.size) { i ->
                    val p = wl[i]
                    Math.abs(p.x) <= range && Math.abs(p.y) <= range && index.within(p, limit)
                }
                val result = ArrayList<List<Pt>>()
                var i = 0
                while (i < wl.size) {
                    if (!inside[i]) { i++; continue }
                    var j = i
                    while (j + 1 < wl.size && inside[j + 1]) j++
                    if (j > i) result.add(wl.subList(i, j + 1))
                    i = j + 1
                }
                result
            }
            for (pointsInBounds in runs) {
                val run = Simplify.cutLong(Simplify.douglasPeucker(pointsInBounds, MapFile.SIMPLIFY_M), cut)
                val ints = toInts(run, scale)
                var s = 0
                while (s < ints.size - 1) {
                    val e = minOf(s + MapFile.MAX_RECORD_POINTS, ints.size)
                    if (e - s >= 2) for ((cls, water) in classes) recs.add(Rec(cls, ints.subList(s, e), water))
                    if (e == ints.size) break
                    s = e - 1
                }
            }
        }

        // Keep every supported layer. The user may choose layers after seeing the full preview.
        val kept: List<Rec> = recs
        val keptAreas: List<Area> = areas
        val magic = MapFile.magicFor(scale, kept.any { it.water }, keptAreas.isNotEmpty())
        fun size() = MapFile.headerBytes(magic) + kept.sumOf { it.bytes } + keptAreas.sumOf { it.bytes } + 4 * routePts.size
        if (size() > MapFile.SOURCE_MAX_BYTES) throw MapTooLargeException("map exceeds the preview limit; select a smaller area")
        val over = size() > MapFile.BUDGET_BYTES

        val buf = ByteBuffer.allocate(size()).order(ByteOrder.LITTLE_ENDIAN)
        val roads = kept.filterNot { it.water }
        val water = kept.filter { it.water }
        val ringCount = keptAreas.sumOf { it.rings.size }
        if (roads.size > 0xffff || water.size > 0xffff || ringCount > 0xffff) throw MapTooLargeException("too many map records")
        val lenM = totalLen.roundToInt().toLong()
        MapFile.putHeader(buf, magic, roads.size, routePts.size, lenM, (origin.lat * 1e7).roundToInt(), (origin.lon * 1e7).roundToInt(), water.size, ringCount, scale)
        for (r in roads + water) {
            buf.put(r.cls.toByte())
            buf.put(r.pts.size.toByte())
            for (p in r.pts) { buf.putShort(p[0].toShort()); buf.putShort(p[1].toShort()) }
        }
        for (area in keptAreas) for ((i, ring) in area.rings.withIndex()) {
            buf.put(if (i == 0) 0.toByte() else 1.toByte())
            buf.putShort(ring.size.toShort())
            for (p in ring) { buf.putShort(p[0].toShort()); buf.putShort(p[1].toShort()) }
        }
        for (p in routePts) { buf.putShort(p[0].toShort()); buf.putShort(p[1].toShort()) }
        return BuiltMap(buf.array(), roads.size, routePts.size, lenM, emptyList(), over)
    }

    /** Clip each line segment before densifying so long ways crossing the rectangle survive. */
    private fun clipLines(points: List<Pt>, minX: Double, minY: Double, maxX: Double, maxY: Double): List<List<Pt>> {
        val result = ArrayList<List<Pt>>()
        var run = ArrayList<Pt>()
        fun flush() { if (run.size >= 2) result.add(run); run = ArrayList() }
        for (i in 1 until points.size) {
            val a = points[i - 1]; val b = points[i]; val dx = b.x - a.x; val dy = b.y - a.y
            var lo = 0.0; var hi = 1.0
            fun edge(p: Double, q: Double): Boolean {
                if (p == 0.0) return q >= 0
                val t = q / p
                if (p < 0) lo = maxOf(lo, t) else hi = minOf(hi, t)
                return lo <= hi
            }
            if (!edge(-dx, a.x - minX) || !edge(dx, maxX - a.x) || !edge(-dy, a.y - minY) || !edge(dy, maxY - a.y)) { flush(); continue }
            val first = Pt(a.x + lo * dx, a.y + lo * dy)
            val last = Pt(a.x + hi * dx, a.y + hi * dy)
            if (run.isNotEmpty() && (kotlin.math.abs(run.last().x - first.x) > 0.001 || kotlin.math.abs(run.last().y - first.y) > 0.001)) flush()
            if (run.isEmpty()) run.add(first)
            run.add(last)
            if (hi < 1.0) flush()
        }
        flush()
        return result
    }

    private fun clipRing(points: List<Pt>, minX: Double, minY: Double, maxX: Double, maxY: Double): List<Pt> {
        var result = if (points.size > 1 && points.first() == points.last()) points.dropLast(1) else points
        for (edge in 0..3) {
            if (result.isEmpty()) break
            val input = result; val out = ArrayList<Pt>()
            fun inside(p: Pt) = when (edge) { 0 -> p.x >= minX; 1 -> p.x <= maxX; 2 -> p.y >= minY; else -> p.y <= maxY }
            fun intersect(a: Pt, b: Pt): Pt {
                val vertical = edge < 2
                val value = when (edge) { 0 -> minX; 1 -> maxX; 2 -> minY; else -> maxY }
                val t = if (vertical) (value - a.x) / (b.x - a.x) else (value - a.y) / (b.y - a.y)
                return Pt(a.x + t * (b.x - a.x), a.y + t * (b.y - a.y))
            }
            var a = input.last()
            for (b in input) {
                if (inside(a) != inside(b)) out.add(intersect(a, b))
                if (inside(b)) out.add(b)
                a = b
            }
            result = out
        }
        return result
    }

    /** Round to whole units of [scale] metres, drop consecutive duplicates; throws if outside i16. The result is in units, not metres. */
    private fun toInts(pts: List<Pt>, scale: Int): List<IntArray> {
        val out = ArrayList<IntArray>(pts.size)
        for (p in pts) {
            val x = (p.x / scale).roundToInt()
            val y = (p.y / scale).roundToInt()
            if (Math.abs(x) > 32767 || Math.abs(y) > 32767) {
                throw MapTooLargeException("point farther than ${32767 * scale / 1000} km from the map centre does not fit the file format")
            }
            if (out.isEmpty() || out.last()[0] != x || out.last()[1] != y) out.add(intArrayOf(x, y))
        }
        return out
    }
}
