package dev.fit3.home.map

import java.net.URLDecoder

open class MapsLinkException(message: String) : Exception(message)

/** A routing failure with a class the band can be told about (docs/band-data-paths.md, route finding codes). */
class RouteException(val kind: Kind, message: String) : MapsLinkException(message) {
    /** NO_ROUTE: no path to or from that point (ZERO_RESULTS, NoRoute, not routable). NET: service unreachable, timed out or failing (5xx). REFUSED: key, quota or permission refused. BAD_ANSWER: unreadable or empty answer. */
    enum class Kind { NO_ROUTE, NET, REFUSED, BAD_ANSWER }
}

/** How the route is travelled; picks the routing profile. */
enum class TravelMode { WALK, BIKE, CAR }

/** One stop of a Google Maps route: known coordinates, or a place name that still needs a lookup. */
sealed class Stop {
    data class At(val p: LatLon) : Stop()
    data class Named(val text: String) : Stop()
}

/** What a Google Maps directions link says: the stops in order and the travel mode it asks for (null = the link does not say). */
class MapsRequest(val stops: List<Stop>, val mode: TravelMode?)

/**
 * Reads a Google Maps directions link without any network access. Handles
 *  - /maps/dir/A/B/C/@view/data=... (coordinates, or names plus the exact coordinates Google keeps in the data part),
 *  - ?api=1&origin=..&destination=..&waypoints=a|b&travelmode=..,
 *  - the old ?saddr=..&daddr=..+to:..&dirflg=.. form.
 */
object MapsLink {
    private val URL_RE = Regex("""https?://[^\s<>"']+""")
    private val COORD_RE = Regex("""^\s*(-?\d{1,3}(?:\.\d+)?)\s*,\s*\+?(-?\d{1,3}(?:\.\d+)?)\s*$""")
    private val DATA_PAIR_RE = Regex("""!1d(-?\d+(?:\.\d+)?)!2d(-?\d+(?:\.\d+)?)""")
    private val DATA_MODE_RE = Regex("""!3e(\d)""")

    /** The first web address in text that was shared or pasted ("Route to X https://maps.app.goo.gl/abc"). */
    fun extractUrl(text: String): String? = URL_RE.find(text.trim())?.value?.trimEnd('.', ',', ')', ';')

    /** Short links that must be followed to reach the long one. */
    fun isShort(url: String): Boolean = host(url).let { it == "goo.gl" || it == "maps.app.goo.gl" || it == "g.co" }

    fun host(url: String): String = url.substringAfter("://", "").substringBefore('/').substringBefore('?').substringBefore('#').substringBefore(':').lowercase()

    fun isGoogleMaps(url: String): Boolean {
        val h = host(url)
        val path = url.substringAfter("://", "").substringAfter('/', "")
        return (h == "maps.google.com" || (h.startsWith("www.google.") || h.startsWith("google.") || h.startsWith("maps.google.")) && (path.startsWith("maps") || h.startsWith("maps.")))
    }

    fun parse(url: String): MapsRequest {
        if (!isGoogleMaps(url)) throw MapsLinkException("This is not a Google Maps link.")
        val noFrag = url.substringBefore('#')
        val path = noFrag.substringBefore('?').substringAfter("://").substringAfter('/', "")
        val query = parseQuery(noFrag.substringAfter('?', ""))
        val full = runCatching { URLDecoder.decode(noFrag, "UTF-8") }.getOrDefault(noFrag)
        return when {
            path.startsWith("maps/dir/") && path.removePrefix("maps/dir/").isNotBlank() && !path.removePrefix("maps/dir/").startsWith("@") -> fromPath(path, full)
            query["api"] == "1" || "origin" in query || "destination" in query -> fromApi(query)
            "daddr" in query -> fromLegacy(query)
            path.startsWith("maps/place") || path.startsWith("maps/search") || "q" in query || "query" in query ->
                throw MapsLinkException("This link shows one place, not directions. In Google Maps choose Directions, add the start and the destination, then share that link.")
            else -> throw MapsLinkException("This link has no directions in it. In Google Maps choose Directions, add the start and the destination, then share that link.")
        }
    }

    private fun parseQuery(q: String): Map<String, String> = q.split('&').filter { it.isNotEmpty() }.associate {
        val k = it.substringBefore('='); val v = it.substringAfter('=', "")
        URLDecoder.decode(k, "UTF-8") to runCatching { URLDecoder.decode(v, "UTF-8") }.getOrDefault(v)
    }

    private fun stopOf(text: String): Stop {
        val t = text.trim()
        if (t.isEmpty()) throw MapsLinkException("The link has an empty stop (for example 'your location'). Fill in a start and a destination in Google Maps first.")
        val m = COORD_RE.matchEntire(t)
        if (m != null) {
            val lat = m.groupValues[1].toDouble(); val lon = m.groupValues[2].toDouble()
            if (lat in -90.0..90.0 && lon in -180.0..180.0) return Stop.At(LatLon(lat, lon))
        }
        return Stop.Named(t)
    }

    private fun fromPath(path: String, full: String): MapsRequest {
        val rest = path.removePrefix("maps/dir/")
        val segs = ArrayList<String>()
        for (raw in rest.split('/')) {
            if (raw.startsWith("@") || raw.startsWith("data=")) break
            segs += runCatching { URLDecoder.decode(raw, "UTF-8") }.getOrDefault(raw)
        }
        while (segs.isNotEmpty() && segs.last().isEmpty()) segs.removeAt(segs.size - 1)
        val data = full.substringAfter("data=", "").substringBefore('?')
        val mode = DATA_MODE_RE.find(data)?.groupValues?.get(1)?.let { modeOfCode(it) }
        val stops = segs.map { stopOf(it) }
        // Google keeps one block per stop in the data part, holding the exact position of a named place; it beats looking the name up again.
        val blocks = stopBlocks(data)
        val exact = if (blocks.size == stops.size) stops.mapIndexed { i, s -> if (s is Stop.Named) blocks[i]?.let { Stop.At(it) } ?: s else s }
            else {
                val pairs = DATA_PAIR_RE.findAll(data).map { LatLon(it.groupValues[2].toDouble(), it.groupValues[1].toDouble()) }.toList()
                if (pairs.size == stops.size && pairs.all { valid(it) }) pairs.map { Stop.At(it) } else stops
            }
        if (exact.size < 2) throw MapsLinkException("The link needs a start and a destination.")
        return MapsRequest(exact, mode)
    }

    private fun valid(p: LatLon) = p.lat in -90.0..90.0 && p.lon in -180.0..180.0

    /** One element of Google's data string ("!1m5", "!3d-22.7"); an "m" element owns the next [count] elements (all levels). */
    private class Node(val tag: String, val value: String) { val kids = ArrayList<Node>() }

    private fun tree(data: String): List<Node> {
        val toks = data.split('!').filter { it.length >= 2 }.mapNotNull { t ->
            val i = t.indexOfFirst { !it.isDigit() }
            if (i <= 0) null else Node(t.substring(0, i + 1), t.substring(i + 1))
        }
        var pos = 0
        fun take(n: Int, into: MutableList<Node>) {
            var left = n
            while (left > 0 && pos < toks.size) {
                val node = toks[pos++]; left--
                if (node.tag.endsWith("m")) {
                    val c = node.value.toIntOrNull() ?: 0
                    val before = pos; take(c, node.kids); left -= (pos - before)
                }
                into += node
            }
        }
        val top = ArrayList<Node>()
        while (pos < toks.size) take(1, top)
        return top
    }

    /**
     * The stops of the directions block (!4m..!4m..), in order: each stop's exact position when Google put one in
     * (!2m2!1d<lon>!2d<lat> or !8m2!3d<lat>!4d<lon>), else null. Empty when the data part has no directions block.
     */
    internal fun stopBlocks(data: String): List<LatLon?> {
        if (data.isEmpty()) return emptyList()
        val outer = tree(data).firstOrNull { n -> n.tag == "4m" && n.kids.any { it.tag == "4m" } } ?: return emptyList()
        val dir = outer.kids.first { it.tag == "4m" }
        return dir.kids.filter { it.tag == "1m" }.map { positionIn(it) }
    }

    private fun positionIn(n: Node): LatLon? {
        fun num(k: List<Node>, tag: String) = k.firstOrNull { it.tag == tag }?.value?.toDoubleOrNull()
        val stack = ArrayDeque(listOf(n))
        while (stack.isNotEmpty()) {
            val m = stack.removeFirst()
            val lon1 = num(m.kids, "1d"); val lat1 = num(m.kids, "2d")
            if (lon1 != null && lat1 != null && valid(LatLon(lat1, lon1))) return LatLon(lat1, lon1)
            val lat3 = num(m.kids, "3d"); val lon4 = num(m.kids, "4d")
            if (lat3 != null && lon4 != null && valid(LatLon(lat3, lon4))) return LatLon(lat3, lon4)
            stack.addAll(m.kids.filter { it.tag.endsWith("m") })
        }
        return null
    }

    private fun modeOfCode(c: String): TravelMode? = when (c) { "0" -> TravelMode.CAR; "1" -> TravelMode.BIKE; "2", "3" -> TravelMode.WALK; else -> null }
    private fun modeOfName(n: String?): TravelMode? = when (n?.lowercase()) { "driving", "d" -> TravelMode.CAR; "bicycling", "b" -> TravelMode.BIKE; "walking", "w", "transit", "r" -> TravelMode.WALK; else -> null }

    private fun fromApi(q: Map<String, String>): MapsRequest {
        val origin = q["origin"] ?: throw MapsLinkException("The link has no start. Fill in the start in Google Maps first.")
        val dest = q["destination"] ?: throw MapsLinkException("The link has no destination.")
        val via = q["waypoints"]?.split('|')?.filter { it.isNotBlank() } ?: emptyList()
        val stops = (listOf(origin) + via + dest).map { stopOf(it) }
        return MapsRequest(stops, modeOfName(q["travelmode"]))
    }

    private fun fromLegacy(q: Map<String, String>): MapsRequest {
        val saddr = q["saddr"] ?: throw MapsLinkException("The link has no start. Fill in the start in Google Maps first.")
        val daddr = q["daddr"] ?: ""
        val stops = (listOf(saddr) + daddr.split(Regex("""\s+to:"""))).map { stopOf(it) }
        return MapsRequest(stops, modeOfName(q["dirflg"]))
    }
}
