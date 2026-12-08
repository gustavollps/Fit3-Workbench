package dev.fit3.home.map

/**
 * The band's "GO <mode> <x> <y> <crc>" reply (watch/maproute.h): travel mode c/b/w, signed decimal map-file units (metres divided by the map scale) east and north of the map origin,
 * and the CRC32 of the band's map file as eight lowercase hex digits. Parsed strictly: the whole text must match, no signs other than '-',
 * no leading zeros, no spaces beyond the single separators, coordinates within the map file's 16-bit range.
 */
data class RouteRequest(val mode: TravelMode, val x: Int, val y: Int, val mapCrc: Long) {
    companion object {
        private val FORMAT = Regex("GO ([cbw]) (0|-?[1-9][0-9]{0,4}) (0|-?[1-9][0-9]{0,4}) ([0-9a-f]{8})")
        /** True for any text that claims to be a route request, valid or not (so a malformed one is answered, not mistaken for a scene command). */
        fun claims(text: String?): Boolean = text != null && text.startsWith("GO ") && text.length <= 64
        fun parse(text: String?): RouteRequest? {
            if (text == null || text.length > 32) return null
            val m = FORMAT.matchEntire(text) ?: return null
            val x = m.groupValues[2].toInt(); val y = m.groupValues[3].toInt()
            if (x !in -32768..32767 || y !in -32768..32767) return null
            val mode = when (m.groupValues[1]) { "c" -> TravelMode.CAR; "b" -> TravelMode.BIKE; else -> TravelMode.WALK }
            return RouteRequest(mode, x, y, m.groupValues[4].toLong(16))
        }
    }
}

/** The outcome codes written to the band's status file (watch/maproute.h; docs/band-data-paths.md). */
enum class RouteOutcome(val code: Int) {
    OK(10), NO_ROUTE(11), NO_START(12), TOO_FAR(13), UNKNOWN_MAP(14), EXPIRED(15), NET(16), REFUSED(17), BAD_ANSWER(18), WRITE_FAIL(19), VERIFY_FAIL(20), BAD_REQUEST(21)
}

/**
 * One route request at a time and each within 15 s of its arrival (boot-relative clock, never wall time). An identical request while one is in
 * flight, or within [WINDOW_MS] of the last admitted one, is a duplicate (the notification bridge can deliver twice) and is dropped without an answer;
 * a different request while one is in flight is [Verdict.BUSY] and answered "expired/busy".
 */
class RouteAdmission(private val clock: () -> Long) {
    enum class Verdict { ADMIT, DUPLICATE, BUSY }
    companion object { const val WINDOW_MS = 15_000L }
    private var inFlight = false
    private var lastText: String? = null
    private var lastAt = 0L
    @Synchronized fun claim(text: String): Pair<Verdict, Long?> {
        val now = clock()
        val repeated = text == lastText && now - lastAt in 0 until WINDOW_MS
        if (repeated) return Verdict.DUPLICATE to null
        if (inFlight) return Verdict.BUSY to null
        inFlight = true; lastText = text; lastAt = now
        return Verdict.ADMIT to now
    }
    @Synchronized fun release() { inFlight = false }
    fun fresh(stamp: Long): Boolean = clock() - stamp in 0..WINDOW_MS
}
