package dev.fit3.home.map

import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * The found-route overlay the band's Map app draws ([PATH], watch/maproute.h): "RTE1", u32 sequence, u32 map CRC, u8 1, u8 0, u16 point count,
 * u32 length in metres, then count x (i16 x, i16 y) map-file units from the map origin. One fixed path, at most [MAX_BYTES] bytes, rewritten whole.
 */
/**
 * The ONE place that knows how map-file coordinates relate to the earth for route finding: a point of the map file is an i16 pair in units of [scaleM]
 * metres east and north of [origin] (the map's origin from its header). Scale 1 stores whole metres; the band parses the same scale from the map header (`mr_*` take it as a parameter). The GO payload, the overlay points and the range check all go through it.
 */
class MapUnits(val origin: LatLon, val scaleM: Int = 1) {
    private val frame = LocalFrame(origin)
    init { require(scaleM >= 1) }
    /** The map-file units (rounded) of a point, or null when it does not fit the i16 range. */
    fun toUnits(p: LatLon): IntArray? {
        val l = frame.toLocal(p)
        if (!l.x.isFinite() || !l.y.isFinite()) return null
        val x = Math.round(l.x / scaleM); val y = Math.round(l.y / scaleM)
        return if (x in LIMIT_MIN..LIMIT_MAX && y in LIMIT_MIN..LIMIT_MAX) intArrayOf(x.toInt(), y.toInt()) else null
    }
    fun toLatLon(x: Int, y: Int): LatLon = frame.toLatLon(Pt(x.toDouble() * scaleM, y.toDouble() * scaleM))
    fun toMetres(units: Double) = units * scaleM
    fun toLocal(p: LatLon): Pt = frame.toLocal(p)
    fun fromLocal(p: Pt): LatLon = frame.toLatLon(p)
    companion object { const val LIMIT_MIN = -32768L; const val LIMIT_MAX = 32767L }
}

object RouteOverlay {
    const val PATH = "${dev.fit3.home.MapSlots.DIR}/maproute.bin"
    const val HEADER = 20
    const val MAX_POINTS = 400
    const val MAX_BYTES = HEADER + 4 * MAX_POINTS
    /** Segments are cut like the map file's (MapFile.cutM of the scale; 126 m at scale 1), under the band's 128 m check. */
    const val SIMPLIFY_M = 3.0

    sealed class Built {
        class Ok(val bytes: ByteArray, val points: Int, val lengthM: Long) : Built()
        /** Fewer than two distinct points: start and end are the same place. */
        object Empty : Built()
        /** A coordinate outside the map file's 16-bit range, or more points than the cap after simplifying and cutting. */
        object TooFar : Built()
    }

    fun build(units: MapUnits, line: List<LatLon>, mapCrc: Long, seq: Int): Built {
        val local = line.map { units.toLocal(it) }
        if (local.any { !it.x.isFinite() || !it.y.isFinite() }) return Built.TooFar
        val cut = Simplify.cutLong(Simplify.douglasPeucker(local, SIMPLIFY_M), MapFile.cutM(units.scaleM))     // simplified and cut in metres, short enough that rounding to units of the map's scale stays under the band's 128 m per-axis check
        val pts = ArrayList<IntArray>()
        for (p in cut) {
            val q = units.toUnits(units.fromLocal(p)) ?: return Built.TooFar
            if (pts.isEmpty() || !pts.last().contentEquals(q)) pts.add(q)
        }
        if (pts.size < 2) return Built.Empty
        if (pts.size > MAX_POINTS) return Built.TooFar
        var len = 0.0
        for (i in 1 until pts.size) len += Math.hypot((pts[i][0] - pts[i - 1][0]).toDouble(), (pts[i][1] - pts[i - 1][1]).toDouble())
        len = units.toMetres(len)
        val b = ByteBuffer.allocate(HEADER + 4 * pts.size).order(ByteOrder.LITTLE_ENDIAN)
        b.put("RTE1".toByteArray(Charsets.US_ASCII)).putInt(seq).putInt(mapCrc.toInt()).put(1).put(0).putShort(pts.size.toShort()).putInt(len.roundToInt())
        for (p in pts) b.putShort(p[0].toShort()).putShort(p[1].toShort())
        return Built.Ok(b.array(), pts.size, len.roundToLong())
    }
    private fun Double.roundToLong() = Math.round(this)

    /** Mirror of the band's mr_parse, for tests: the points, or null when the band would refuse the file. */
    fun decode(bytes: ByteArray, scaleM: Int = 1): Pair<Long, List<IntArray>>? {
        if (bytes.size < HEADER || bytes.size > MAX_BYTES || String(bytes, 0, 4, Charsets.US_ASCII) != "RTE1") return null
        val b = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN); b.position(12)
        val kind = b.get().toInt(); val zero = b.get().toInt(); val n = b.short.toInt() and 0xFFFF; b.int
        if (kind != 1 || zero != 0 || n < 2 || n > MAX_POINTS || bytes.size != HEADER + 4 * n) return null
        val pts = List(n) { intArrayOf(b.short.toInt(), b.short.toInt()) }
        for (i in 1 until n) if (abs(pts[i][0] - pts[i - 1][0]) * scaleM > 128 || abs(pts[i][1] - pts[i - 1][1]) * scaleM > 128) return null
        return (ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN).getInt(8).toLong() and 0xffffffffL) to pts
    }
}

/** The 8-byte status file [PATH] ("RRS1", u8 sequence 1..255, u8 code, u16 zero): the phone's answer to a request (watch/maproute.h). */
object RouteStatus {
    const val PATH = "${dev.fit3.home.MapSlots.DIR}/maproutest.bin"
    const val SIZE = 8
    fun nextSeq(current: Int): Int = current % 255 + 1
    fun encode(seq: Int, outcome: RouteOutcome): ByteArray {
        require(seq in 1..255)
        return ByteBuffer.allocate(SIZE).order(ByteOrder.LITTLE_ENDIAN).put("RRS1".toByteArray(Charsets.US_ASCII)).put(seq.toByte()).put(outcome.code.toByte()).putShort(0).array()
    }
}
