package dev.fit3.home.map

import org.junit.Assert.*
import org.junit.Test
import java.io.IOException

class MapDownloadTest {
    private class Fake(val script: (String, Int) -> Any) : OverpassFetcher {
        val calls = ArrayList<String>()
        override fun post(server: String, query: String): FetchResponse {
            calls += server
            val r = script(server, calls.count { it == server })
            if (r is IOException) throw r
            return r as FetchResponse
        }
    }
    private val a = "https://a.example/api"; private val b = "https://b.example/api"
    private val sleeps = ArrayList<Long>()
    private fun fetch(f: Fake, cancelled: () -> Boolean = { false }) = MapDownload.fetch("q", f, listOf(a, b), 7, { sleeps += it }, cancelled)

    @Test fun firstServerOk() { assertEquals("x", fetch(Fake { _, _ -> FetchResponse(200, "x") })); }

    @Test fun retryOnceThenSucceeds() {
        val f = Fake { _, n -> if (n == 1) FetchResponse(429, "") else FetchResponse(200, "ok") }
        assertEquals("ok", fetch(f)); assertEquals(listOf(a, a), f.calls); assertEquals(listOf(7L), sleeps)
    }

    @Test fun retryTwiceThenNextServer() {
        val f = Fake { s, _ -> if (s == a) FetchResponse(504, "") else FetchResponse(200, "from b") }
        assertEquals("from b", fetch(f)); assertEquals(listOf(a, a, b), f.calls)
    }

    @Test fun otherStatusSkipsRetry() {
        val f = Fake { s, _ -> if (s == a) FetchResponse(400, "") else FetchResponse(200, "b") }
        assertEquals("b", fetch(f)); assertEquals(listOf(a, b), f.calls)
    }

    @Test fun networkErrorFallsBack() {
        val f = Fake { s, _ -> if (s == a) IOException("timeout") else FetchResponse(200, "b") }
        assertEquals("b", fetch(f)); assertEquals(listOf(a, a, b), f.calls)
    }

    @Test fun allFail() {
        val f = Fake { _, _ -> FetchResponse(429, "") }
        val e = try { fetch(f); null } catch (e: DownloadFailed) { e }
        assertNotNull(e); assertEquals(4, f.calls.size); assertTrue(e!!.message!!.contains("a.example: HTTP 429"))
    }

    @Test fun cancelStops() {
        var stop = false
        val f = Fake { _, _ -> stop = true; FetchResponse(429, "") }
        try { fetch(f) { stop }; fail() } catch (_: DownloadCancelled) {}
        assertEquals(1, f.calls.size)
    }

    @Test fun pipelineRouteAndJsonToMapBytes() {
        val frame = LocalFrame(LatLon(48.0, 11.0))
        val route = listOf(frame.toLatLon(Pt(0.0, 0.0)), frame.toLatLon(Pt(1500.0, 0.0)))
        fun g(x: Double, y: Double) = frame.toLatLon(Pt(x, y)).let { """{"lat":${it.lat},"lon":${it.lon}}""" }
        val json = """{"elements":[
          {"type":"way","id":1,"tags":{"highway":"residential"},"geometry":[${g(0.0, 50.0)},${g(800.0, 60.0)}]},
          {"type":"way","id":2,"tags":{"highway":"footway"},"geometry":[${g(100.0, -80.0)},${g(900.0, -80.0)}]},
          {"type":"way","id":3,"tags":{"highway":"steps"},"geometry":[${g(0.0, 20.0)},${g(50.0, 20.0)}]},
          {"type":"way","id":4,"tags":{"waterway":"river"},"geometry":[${g(0.0, 70.0)},${g(800.0, 70.0)}]}]}"""
        var query = ""
        val f = object : OverpassFetcher { override fun post(server: String, query0: String): FetchResponse { query = query0; return FetchResponse(200, json) } }
        val msgs = ArrayList<String>()
        val built = MapPipeline.run(route, 300.0, f, listOf(a), 0, {}, { false }) { msgs += it }
        assertTrue(query.startsWith("[out:json]"))
        assertTrue(query.contains("waterway"))
        val d = MapFile.decode(built.bytes)
        assertEquals(2, d.roadCount)                       // steps dropped
        assertEquals(setOf(2, 3), d.roads.map { it.cls }.toSet())
        assertEquals(1, d.waterways.size)
        assertEquals(1500L, built.routeLengthM)
        assertFalse(built.overBudget); assertTrue(built.droppedClasses.isEmpty())
        assertTrue(msgs.any { it.startsWith("Building") })
    }

    @Test fun pipelineBadJson() {
        val f = object : OverpassFetcher { override fun post(server: String, query: String) = FetchResponse(200, "<html>busy</html>") }
        try { MapPipeline.run(listOf(LatLon(48.0, 11.0), LatLon(48.01, 11.0)), 300.0, f, listOf(a), 0); fail() } catch (_: DownloadFailed) {}
    }

    @Test fun pipelineRejectsPartialOverpassResponse() {
        val f = object : OverpassFetcher { override fun post(server: String, query: String) = FetchResponse(200, """{"elements":[],"remark":"runtime error: timeout"}""") }
        try { MapPipeline.run(listOf(LatLon(48.0, 11.0), LatLon(48.01, 11.0)), 300.0, f, listOf(a), 0); fail() } catch (_: DownloadFailed) {}
    }
}
