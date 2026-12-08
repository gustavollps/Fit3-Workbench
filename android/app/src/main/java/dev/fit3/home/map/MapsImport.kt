package dev.fit3.home.map

import org.json.JSONObject
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLDecoder
import java.net.URLEncoder

/** One HTTP answer without redirect handling: [location] is the Location header of a 3xx. */
class LinkResponse(val status: Int, val location: String?, val body: String)

/** The HTTP part of the import, behind an interface so redirects, lookups and routing are testable with a fake. Blocking; only network failures throw. */
interface LinkHttp {
    fun get(url: String): LinkResponse
    /** POST of a JSON [body]; [headers] are extra request headers. */
    fun postJson(url: String, headers: Map<String, String>, body: String): LinkResponse = throw UnsupportedOperationException("POST not supported")
}

class HttpLinkClient(private val maxBytes: Int = 8 shl 20) : LinkHttp {
    override fun get(url: String): LinkResponse = call(url, null, emptyMap())
    override fun postJson(url: String, headers: Map<String, String>, body: String): LinkResponse = call(url, body, headers)

    private fun call(url: String, body: String?, headers: Map<String, String>): LinkResponse {
        require(url.startsWith("https://")) { "https only" }
        val c = URL(url).openConnection() as HttpURLConnection
        try {
            c.instanceFollowRedirects = false; c.connectTimeout = 15_000; c.readTimeout = 30_000
            c.setRequestProperty("User-Agent", OverpassServers.USER_AGENT)
            c.setRequestProperty("Accept", "application/json, text/html;q=0.5")
            for ((k, v) in headers) c.setRequestProperty(k, v)
            if (body != null) {
                c.requestMethod = "POST"; c.doOutput = true
                c.setRequestProperty("Content-Type", "application/json; charset=UTF-8")
                c.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
            }
            val status = c.responseCode
            val stream = if (status in 200..299) c.inputStream else c.errorStream
            val out = java.io.ByteArrayOutputStream()
            if (stream != null) stream.use {
                val buf = ByteArray(16 * 1024)
                while (true) { val n = it.read(buf); if (n < 0) break; out.write(buf, 0, n); if (out.size() > maxBytes) throw IOException("answer too large") }
            }
            return LinkResponse(status, c.getHeaderField("Location"), out.toString("UTF-8"))
        } finally { c.disconnect() }
    }
}

class ImportedRoute(val gpx: String, val name: String, val points: List<LatLon>)

object GpxWriter {
    fun track(name: String, pts: List<LatLon>): String {
        val sb = StringBuilder("""<?xml version="1.0" encoding="UTF-8"?>""" + "\n" + """<gpx version="1.1" creator="fit3-home-companion" xmlns="http://www.topografix.com/GPX/1/1">""" + "\n")
        sb.append("<trk><name>").append(esc(name)).append("</name><trkseg>\n")
        for (p in pts) sb.append("<trkpt lat=\"").append(fmt(p.lat)).append("\" lon=\"").append(fmt(p.lon)).append("\"/>\n")
        return sb.append("</trkseg></trk></gpx>\n").toString()
    }
    private fun fmt(v: Double) = String.format(java.util.Locale.ROOT, "%.6f", v)
    private fun esc(s: String) = s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;")
}

/** Routing service used to turn the stops from a Google Maps link into a route line. */
enum class RoutingProvider { GOOGLE, OPENSTREETMAP }

class MapsImport(private val http: LinkHttp, private val routesKey: String, private val progress: (String) -> Unit = {}, private val cancelled: () -> Boolean = { false }, private val provider: RoutingProvider = RoutingProvider.GOOGLE) {
    companion object {
        const val MAX_STOPS = 25
        /** Half the side of the box a bare place name is looked up in, around a stop with a known position (~110 km). */
        const val NEAR_DEG = 1.0
        const val ROUTER = "https://routes.googleapis.com/directions/v2:computeRoutes"
        const val OSM_ROUTER = "https://routing.openstreetmap.de"
        private val OSM_PROFILE = mapOf(TravelMode.WALK to "routed-foot", TravelMode.BIKE to "routed-bike", TravelMode.CAR to "routed-car")
        const val GEOCODER = "https://nominatim.openstreetmap.org/search"
        private val GOOGLE_MODE = mapOf(TravelMode.WALK to "WALK", TravelMode.BIKE to "BICYCLE", TravelMode.CAR to "DRIVE")

        /** Google's encoded polyline (precision 5). */
        fun decodePolyline(enc: String): List<LatLon> {
            val out = ArrayList<LatLon>(); var i = 0; var lat = 0; var lon = 0
            fun next(): Int {
                var shift = 0; var r = 0
                while (true) {
                    if (i >= enc.length) throw MapsLinkException("Google sent a truncated route line.")
                    val b = enc[i++].code - 63; r = r or ((b and 0x1f) shl shift); shift += 5
                    if (b < 0x20) break
                }
                return if (r and 1 != 0) (r shr 1).inv() else r shr 1
            }
            while (i < enc.length) { lat += next(); lon += next(); out += LatLon(lat / 1e5, lon / 1e5) }
            return out
        }
    }

    /** [text] is what was pasted or shared. The travel mode is the link's own (driving when it says nothing, as Google Maps does). */
    fun run(text: String): ImportedRoute {
        val url = MapsLink.extractUrl(text) ?: throw MapsLinkException("No web address found. Paste the Google Maps link.")
        val long = resolve(url)
        val req = MapsLink.parse(long)
        if (req.stops.size > MAX_STOPS) throw MapsLinkException("The link has ${req.stops.size} stops; at most $MAX_STOPS are supported.")
        val travel = req.mode ?: TravelMode.CAR
        // A bare name ("McDonald's") matches places worldwide; look it up near a stop whose position is known.
        val anchor = req.stops.firstNotNullOfOrNull { (it as? Stop.At)?.p }
        val pts = req.stops.mapIndexed { i, s ->
            when (s) {
                is Stop.At -> s.p
                is Stop.Named -> { progress("Looking up ${s.text} ..."); geocode(s.text, i, anchor) }
            }
        }
        progress("Finding the route ...")
        val line = route(pts, travel)
        val name = nameOf(req.stops)
        return ImportedRoute(GpxWriter.track(name, line), name, line)
    }

    /** Follows short links (and Google's consent page) to the long address; any other address is returned as it is. */
    fun resolve(url: String): String {
        var u = url
        repeat(6) {
            if (cancelled()) throw MapsLinkException("Cancelled.")
            val host = MapsLink.host(u)
            if (host == "consent.google.com" || host == "consent.youtube.com") {
                val c = u.substringAfter("continue=", "").substringBefore('&')
                if (c.isNotEmpty()) { u = URLDecoder.decode(c, "UTF-8"); return@repeat }
            }
            if (!MapsLink.isShort(u)) return u
            progress("Opening the short link ...")
            val r = try { http.get(u) } catch (e: IOException) { throw MapsLinkException("Could not open the short link (${e.message ?: e.javaClass.simpleName}). Check the connection.") }
            val next = r.location
            if (r.status !in 300..399 || next.isNullOrEmpty()) throw MapsLinkException("The short link did not lead anywhere (HTTP ${r.status}). Paste the long link from the browser address bar instead.")
            u = if (next.startsWith("/")) "https://" + MapsLink.host(u) + next else next
        }
        return u
    }

    private fun geocode(name: String, index: Int, near: LatLon?): LatLon {
        if (cancelled()) throw MapsLinkException("Cancelled.")
        val box = near?.let { String.format(java.util.Locale.ROOT, "&viewbox=%.4f,%.4f,%.4f,%.4f&bounded=1", it.lon - NEAR_DEG, it.lat + NEAR_DEG, it.lon + NEAR_DEG, it.lat - NEAR_DEG) } ?: ""
        val r = try { http.get("$GEOCODER?format=jsonv2&limit=1$box&q=" + URLEncoder.encode(name, "UTF-8")) } catch (e: IOException) { throw MapsLinkException("Could not look up \"$name\" (${e.message ?: e.javaClass.simpleName}).") }
        if (r.status != 200) throw MapsLinkException("Place lookup failed for \"$name\" (HTTP ${r.status}).")
        val arr = try { org.json.JSONArray(r.body) } catch (e: org.json.JSONException) { throw MapsLinkException("Place lookup sent an unreadable answer for \"$name\".") }
        if (arr.length() == 0) throw MapsLinkException(if (near != null) "\"$name\" was not found near the other stops. In Google Maps pick the exact place from the list, then share again." else "\"$name\" was not found. Use a link that has coordinates, or pick a more specific place.")
        val o = arr.getJSONObject(0)
        val lat = o.optString("lat").toDoubleOrNull(); val lon = o.optString("lon").toDoubleOrNull()
        if (lat == null || lon == null) throw MapsLinkException("Place lookup sent no position for \"$name\".")
        return LatLon(lat, lon)
    }

    /** One routed leg between two points for a tap on the band's map; the same routers as [run]. Throws [RouteException]. */
    fun routeBetween(from: LatLon, to: LatLon, mode: TravelMode): List<LatLon> = route(listOf(from, to), mode)

    private fun route(stops: List<LatLon>, mode: TravelMode): List<LatLon> {
        if (cancelled()) throw MapsLinkException("Cancelled.")
        if (provider == RoutingProvider.OPENSTREETMAP) return osmRoute(stops, mode)
        if (routesKey.isBlank()) throw RouteException(RouteException.Kind.REFUSED, "No Google Routes API key is configured. Add one in map routing settings, or select OpenStreetMap.")
        fun wp(p: LatLon) = JSONObject().put("location", JSONObject().put("latLng", JSONObject().put("latitude", p.lat).put("longitude", p.lon)))
        val body = JSONObject().put("origin", wp(stops.first())).put("destination", wp(stops.last()))
            .put("travelMode", GOOGLE_MODE.getValue(mode)).put("polylineQuality", "HIGH_QUALITY").put("polylineEncoding", "ENCODED_POLYLINE")
        if (mode == TravelMode.CAR) body.put("routingPreference", "TRAFFIC_UNAWARE")
        if (stops.size > 2) body.put("intermediates", org.json.JSONArray(stops.subList(1, stops.size - 1).map { wp(it) }))
        val headers = mapOf("X-Goog-Api-Key" to routesKey, "X-Goog-FieldMask" to "routes.polyline.encodedPolyline")
        val r = try { http.postJson(ROUTER, headers, body.toString()) }
        catch (e: IOException) { throw RouteException(RouteException.Kind.NET, "Could not reach Google (${e.message ?: e.javaClass.simpleName}).") }
        val j = try { JSONObject(r.body) } catch (e: org.json.JSONException) {
            throw RouteException(if (r.status >= 500) RouteException.Kind.NET else RouteException.Kind.BAD_ANSWER, "Google sent an unreadable answer (HTTP ${r.status}).") }
        j.optJSONObject("error")?.let { e ->
            val msg = e.optString("message", "").ifEmpty { e.optString("status", "unknown") }
            when (e.optString("status")) {
                "PERMISSION_DENIED", "UNAUTHENTICATED" -> throw RouteException(RouteException.Kind.REFUSED, "Google refused the key: $msg")
                "INVALID_ARGUMENT", "NOT_FOUND" -> throw RouteException(RouteException.Kind.NO_ROUTE, "Google could not route these stops: $msg")
                "RESOURCE_EXHAUSTED" -> throw RouteException(RouteException.Kind.REFUSED, "Google's routing quota is used up: $msg")
                else -> throw RouteException(if (r.status >= 500 || r.status == 429) RouteException.Kind.NET else RouteException.Kind.REFUSED, "Google routing failed (HTTP ${r.status}): $msg")
            }
        }
        val routes = j.optJSONArray("routes")
        val enc = routes?.optJSONObject(0)?.optJSONObject("polyline")?.optString("encodedPolyline", "").orEmpty()
        if (enc.isEmpty()) throw RouteException(RouteException.Kind.NO_ROUTE, "Google found no ${mode.name.lowercase()} route between these stops.")
        val out = try { decodePolyline(enc) } catch (e: MapsLinkException) { throw RouteException(RouteException.Kind.BAD_ANSWER, e.message ?: "Unreadable route line.") }
        if (out.size < 2) throw RouteException(RouteException.Kind.BAD_ANSWER, "The route has fewer than two points.")
        return out
    }

    private fun osmRoute(stops: List<LatLon>, mode: TravelMode): List<LatLon> {
        val coords = stops.joinToString(";") { String.format(java.util.Locale.ROOT, "%.6f,%.6f", it.lon, it.lat) }
        val r = try { http.get("$OSM_ROUTER/${OSM_PROFILE.getValue(mode)}/route/v1/driving/$coords?overview=full&geometries=geojson&steps=false") }
        catch (e: IOException) { throw RouteException(RouteException.Kind.NET, "Could not reach the OpenStreetMap routing service (${e.message ?: e.javaClass.simpleName}).") }
        val j = try { JSONObject(r.body) } catch (e: org.json.JSONException) {
            throw RouteException(if (r.status >= 500) RouteException.Kind.NET else if (r.status == 429 || r.status == 403) RouteException.Kind.REFUSED else RouteException.Kind.BAD_ANSWER, "OpenStreetMap routing sent an unreadable answer (HTTP ${r.status}).") }
        if (r.status != 200 || j.optString("code") != "Ok") {
            val code = j.optString("code", "HTTP ${r.status}")
            val kind = when {
                code == "NoRoute" || code == "NoSegment" -> RouteException.Kind.NO_ROUTE
                r.status >= 500 -> RouteException.Kind.NET
                r.status == 429 || r.status == 403 -> RouteException.Kind.REFUSED
                else -> RouteException.Kind.BAD_ANSWER
            }
            throw RouteException(kind, "OpenStreetMap could not find a ${mode.name.lowercase()} route ($code).")
        }
        val coordinates = j.optJSONArray("routes")?.optJSONObject(0)?.optJSONObject("geometry")?.optJSONArray("coordinates")
            ?: throw RouteException(RouteException.Kind.BAD_ANSWER, "OpenStreetMap routing sent no route line.")
        val out = try { (0 until coordinates.length()).map { i -> coordinates.getJSONArray(i).let { LatLon(it.getDouble(1), it.getDouble(0)) } } }
        catch (e: org.json.JSONException) { throw RouteException(RouteException.Kind.BAD_ANSWER, "OpenStreetMap routing sent an unreadable route line.") }
        if (out.size < 2) throw RouteException(RouteException.Kind.BAD_ANSWER, "The route has fewer than two points.")
        return out
    }

    private fun nameOf(stops: List<Stop>): String {
        fun label(s: Stop) = (s as? Stop.Named)?.text?.substringBefore(',')?.trim()?.takeIf { it.isNotEmpty() }
        val a = label(stops.first()); val b = label(stops.last())
        return if (a != null && b != null) "$a to $b" else b?.let { "To $it" } ?: a?.let { "From $it" } ?: "Google Maps route"
    }
}
