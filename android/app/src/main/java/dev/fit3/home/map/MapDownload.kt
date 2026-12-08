package dev.fit3.home.map

import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder

/** One HTTP answer from an Overpass server. */
class FetchResponse(val status: Int, val body: String)

/** The HTTP part of the map download, behind an interface so the retry and fallback logic is testable with a fake. Blocking. */
interface OverpassFetcher {
    /** POSTs [query] to [server]; any HTTP status is returned as a response, only network failures throw [IOException]. */
    fun post(server: String, query: String): FetchResponse
    /** Aborts a [post] in progress (called from another thread). */
    fun cancel() {}
}

class DownloadCancelled : Exception("cancelled")
class DownloadFailed(message: String) : Exception(message)

object OverpassServers {
    val DEFAULT = listOf("https://overpass.openstreetmap.fr/api/interpreter", "https://overpass-api.de/api/interpreter", "https://maps.mail.ru/osm/tools/overpass/api/interpreter", "https://overpass.kumi.systems/api/interpreter")
    const val USER_AGENT = "fit3-home-companion/0.1"
}

/** Tries each server in order; a 429/504 (or a network error) is retried once on the same server after [backoffMs], then the next server is used. */
object MapDownload {
    fun fetch(query: String, fetcher: OverpassFetcher, servers: List<String> = OverpassServers.DEFAULT, backoffMs: Long = 5000,
              sleep: (Long) -> Unit = { Thread.sleep(it) }, cancelled: () -> Boolean = { false }, progress: (String) -> Unit = {}): String {
        val problems = ArrayList<String>()
        for (server in servers) {
            val host = hostOf(server)
            var attempt = 0
            while (attempt < 2) {
                if (cancelled()) throw DownloadCancelled()
                attempt++
                progress(if (attempt == 1) "Asking $host ..." else "Retrying $host ...")
                val r = try { fetcher.post(server, query) } catch (e: IOException) {
                    if (cancelled()) throw DownloadCancelled()
                    problems += "$host: ${e.message ?: e.javaClass.simpleName}"
                    if (attempt < 2) { sleep(backoffMs); continue } else break
                }
                if (cancelled()) throw DownloadCancelled()
                when {
                    r.status == 200 -> return r.body
                    r.status == 429 || r.status == 504 -> {
                        problems += "$host: HTTP ${r.status}"
                        if (attempt < 2) { progress("$host is busy (HTTP ${r.status}); waiting ..."); sleep(backoffMs) }
                    }
                    else -> { problems += "$host: HTTP ${r.status}"; break }
                }
            }
        }
        throw DownloadFailed("No Overpass server answered (" + problems.joinToString("; ") + ")")
    }

    private fun hostOf(url: String) = url.substringAfter("://").substringBefore('/')
}

/** Route + width -> download -> parse -> file bytes. */
object MapPipeline {
    fun run(route: List<LatLon>, corridorWidthM: Double, fetcher: OverpassFetcher, servers: List<String> = OverpassServers.DEFAULT, backoffMs: Long = 5000,
            sleep: (Long) -> Unit = { Thread.sleep(it) }, cancelled: () -> Boolean = { false }, progress: (String) -> Unit = {}): BuiltMap {
        val q = OverpassQuery.build(route, corridorWidthM)
        val json = MapDownload.fetch(q.text, fetcher, servers, backoffMs, sleep, cancelled, progress)
        if (cancelled()) throw DownloadCancelled()
        progress("Building the map ...")
        val ways = try { OverpassQuery.parse(json) } catch (e: org.json.JSONException) { throw DownloadFailed("Overpass sent an unreadable answer (${e.message})") }
        return MapBuilder.build(route, ways, corridorWidthM)
    }
    fun runArea(bounds: MapBounds, fetcher: OverpassFetcher, servers: List<String> = OverpassServers.DEFAULT, backoffMs: Long = 5000,
                sleep: (Long) -> Unit = { Thread.sleep(it) }, cancelled: () -> Boolean = { false }, progress: (String) -> Unit = {}): BuiltMap {
        val json = MapDownload.fetch(OverpassQuery.buildArea(bounds).text, fetcher, servers, backoffMs, sleep, cancelled, progress)
        if (cancelled()) throw DownloadCancelled()
        progress("Building the map ...")
        val ways = try { OverpassQuery.parse(json) } catch (e: org.json.JSONException) { throw DownloadFailed("Overpass sent an unreadable answer (${e.message})") }
        return MapBuilder.buildArea(bounds, ways)
    }

}

/** The real fetcher: HTTPS POST of `data=<query>` with a generic User-Agent. */
class HttpOverpassFetcher(private val maxBytes: Int = 40 shl 20) : OverpassFetcher {
    @Volatile private var current: HttpURLConnection? = null

    override fun post(server: String, query: String): FetchResponse {
        require(server.startsWith("https://")) { "https only" }
        val c = URL(server).openConnection() as HttpURLConnection
        current = c
        try {
            c.requestMethod = "POST"; c.doOutput = true; c.connectTimeout = 15_000; c.readTimeout = 45_000
            c.setRequestProperty("User-Agent", OverpassServers.USER_AGENT)
            c.setRequestProperty("Content-Type", "application/x-www-form-urlencoded; charset=utf-8")
            c.setRequestProperty("Accept", "application/json")
            c.outputStream.use { it.write(("data=" + URLEncoder.encode(query, "UTF-8")).toByteArray(Charsets.UTF_8)) }
            val status = c.responseCode
            val stream = if (status in 200..299) c.inputStream else c.errorStream
            val out = java.io.ByteArrayOutputStream()
            if (stream != null) stream.use {
                val buf = ByteArray(16 * 1024)
                while (true) {
                    val n = it.read(buf); if (n < 0) break
                    out.write(buf, 0, n)
                    if (out.size() > maxBytes) throw IOException("answer larger than ${maxBytes shr 20} MB")
                }
            }
            return FetchResponse(status, if (status == 200) out.toString("UTF-8") else "")
        } finally { current = null; c.disconnect() }
    }

    override fun cancel() { current?.disconnect() }
}
