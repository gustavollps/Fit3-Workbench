package dev.fit3.home.map

import org.junit.Assert.*
import org.junit.Test

class MapsImportTest {
    private class Fake(val answers: (String) -> LinkResponse) : LinkHttp {
        val urls = ArrayList<String>(); val posts = ArrayList<org.json.JSONObject>(); val postHeaders = ArrayList<Map<String, String>>()
        override fun get(url: String): LinkResponse { urls += url; return answers(url) }
        override fun postJson(url: String, headers: Map<String, String>, body: String): LinkResponse { urls += url; posts += org.json.JSONObject(body); postHeaders += headers; return answers(url) }
    }
    private fun ok(body: String) = LinkResponse(200, null, body)
    /** Google's own documentation example: (38.5,-120.2) (40.7,-120.95) (43.252,-126.453). */
    private val line = "_p~iF~ps|U_ulLnnqC_mqNvxq`@"
    private val google = """{"routes":[{"polyline":{"encodedPolyline":"${line.replace("\\", "\\\\")}"}}]}"""
    private fun import(http: LinkHttp, text: String, key: String = "K") = MapsImport(http, key).run(text)
    private fun fail(u: String): LinkResponse = throw AssertionError("unexpected request $u")

    @Test fun openStreetMapRoutingUsesLinkProfileAndStopsWithoutAKey() {
        val http = Fake { ok("""{"code":"Ok","routes":[{"geometry":{"coordinates":[[8.0,47.0],[8.1,47.1]]}}]}""") }
        val route = MapsImport(http, "", provider = RoutingProvider.OPENSTREETMAP).run("https://www.google.com/maps/dir/47.0,8.0/47.1,8.1/data=!4m2!4m1!3e2")
        assertTrue(http.urls.single().contains("/routed-foot/route/v1/driving/8.000000,47.000000;8.100000,47.100000"))
        assertEquals(listOf(LatLon(47.0, 8.0), LatLon(47.1, 8.1)), route.points)
        assertTrue(http.posts.isEmpty())
    }

    @Test fun openStreetMapRoutingReportsNoRoute() {
        val error = assertThrows(MapsLinkException::class.java) {
            MapsImport(Fake { ok("""{"code":"NoRoute"}""") }, "", provider = RoutingProvider.OPENSTREETMAP)
                .run("https://www.google.com/maps/dir/47.0,8.0/47.1,8.1/")
        }
        assertTrue(error.message!!.contains("NoRoute"))
    }

    @Test fun polylineDecodes() {
        val p = MapsImport.decodePolyline(line)
        assertEquals(listOf(LatLon(38.5, -120.2), LatLon(40.7, -120.95), LatLon(43.252, -126.453)), p)
    }

    @Test fun coordinateLinkIsRoutedByGoogleAndWrittenAsGpx() {
        val http = Fake { if (it.startsWith(MapsImport.ROUTER)) ok(google) else fail(it) }
        val r = import(http, "see https://www.google.com/maps/dir/47.3769,8.5417/47.2,8.6/")
        assertEquals(1, http.urls.size)
        val b = http.posts[0]
        assertEquals("DRIVE", b.getString("travelMode"))
        assertEquals(8.5417, b.getJSONObject("origin").getJSONObject("location").getJSONObject("latLng").getDouble("longitude"), 1e-9)
        assertEquals(47.2, b.getJSONObject("destination").getJSONObject("location").getJSONObject("latLng").getDouble("latitude"), 1e-9)
        assertFalse(b.has("intermediates"))
        assertEquals("K", http.postHeaders[0]["X-Goog-Api-Key"])
        assertEquals(3, r.points.size)
        assertEquals(r.points.map { Pair(Math.round(it.lat * 1e5), Math.round(it.lon * 1e5)) }, GpxRoute.parse(r.gpx).map { Pair(Math.round(it.lat * 1e5), Math.round(it.lon * 1e5)) })
        assertEquals("Google Maps route", r.name)
    }

    @Test fun travelModeComesFromTheLinkAndMiddleStopsAreIntermediates() {
        val base = "https://www.google.com/maps/dir/47.0,8.0/47.05,8.05/47.1,8.1/data=!4m2!4m1!3e"
        for ((code, mode) in listOf("0" to "DRIVE", "1" to "BICYCLE", "2" to "WALK")) {
            val http = Fake { ok(google) }; import(http, base + code)
            assertEquals(mode, http.posts[0].getString("travelMode"))
            assertEquals(1, http.posts[0].getJSONArray("intermediates").length())
            assertEquals(8.05, http.posts[0].getJSONArray("intermediates").getJSONObject(0).getJSONObject("location").getJSONObject("latLng").getDouble("longitude"), 1e-9)
        }
    }

    @Test fun missingKeyAndGoogleErrorsAreExplained() {
        val noKey = assertThrows(MapsLinkException::class.java) { import(Fake { fail(it) }, "https://www.google.com/maps/dir/47.0,8.0/47.1,8.1/", key = "") }
        assertTrue(noKey.message!!, noKey.message!!.contains("No Google Routes API key"))
        val denied = assertThrows(MapsLinkException::class.java) { import(Fake { LinkResponse(403, null, """{"error":{"code":403,"message":"Permission denied on the service.","status":"PERMISSION_DENIED"}}""") }, "https://www.google.com/maps/dir/47.0,8.0/47.1,8.1/") }
        assertTrue(denied.message!!, denied.message!!.contains("refused the key"))
        val none = assertThrows(MapsLinkException::class.java) { import(Fake { ok("{}") }, "https://www.google.com/maps/dir/47.0,8.0/47.1,8.1/") }
        assertTrue(none.message!!, none.message!!.contains("no car route"))
        assertThrows(MapsLinkException::class.java) { import(Fake { throw java.io.IOException("offline") }, "https://www.google.com/maps/dir/47.0,8.0/47.1,8.1/") }
        assertThrows(MapsLinkException::class.java) { import(Fake { ok("x") }, "https://www.google.com/maps/dir/47.0,8.0/47.1,8.1/") }
        assertThrows(MapsLinkException::class.java) { import(Fake { ok("x") }, "no link") }
    }

    @Test fun shortLinkIsFollowedAndConsentPageIsSkipped() {
        val http = Fake {
            when {
                it == "https://maps.app.goo.gl/abc" -> LinkResponse(302, "https://consent.google.com/m?continue=https%3A%2F%2Fwww.google.com%2Fmaps%2Fdir%2F47.0%2C8.0%2F47.1%2C8.1%2F&gl=CH", "")
                it.startsWith(MapsImport.ROUTER) -> ok(google)
                else -> fail(it)
            }
        }
        val r = import(http, "https://maps.app.goo.gl/abc")
        assertEquals(2, http.urls.size); assertEquals(3, r.points.size)
    }

    @Test fun shortLinkWithoutRedirectIsAnError() {
        val e = assertThrows(MapsLinkException::class.java) { import(Fake { ok("<html>") }, "https://maps.app.goo.gl/abc") }
        assertTrue(e.message!!, e.message!!.contains("did not lead anywhere"))
    }

    @Test fun namedStopsAreLookedUpAndNamedInTheRoute() {
        val http = Fake {
            when {
                it.contains("nominatim") && it.contains("Zurich") -> ok("""[{"lat":"47.3769","lon":"8.5417"}]""")
                it.contains("nominatim") && it.contains("Bern") -> ok("""[{"lat":"46.9480","lon":"7.4474"}]""")
                it.startsWith(MapsImport.ROUTER) -> ok(google)
                else -> fail(it)
            }
        }
        val r = import(http, "https://www.google.com/maps/dir/Zurich,+Switzerland/Bern,+Switzerland/")
        assertEquals("Zurich to Bern", r.name)
        assertEquals(7.4474, http.posts[0].getJSONObject("destination").getJSONObject("location").getJSONObject("latLng").getDouble("longitude"), 1e-9)
    }

    @Test fun bareNameIsLookedUpNearAStopWithAKnownPosition() {
        val http = Fake {
            when {
                it.contains("nominatim") -> ok("""[{"lat":"47.38","lon":"8.54"}]""")
                it.startsWith(MapsImport.ROUTER) -> ok(google)
                else -> fail(it)
            }
        }
        import(http, "https://www.google.com/maps/dir/47.3769,8.5417/Bakery/")
        val q = http.urls.first { it.contains("nominatim") }
        assertTrue(q, q.contains("&viewbox=7.5417,48.3769,9.5417,46.3769&bounded=1"))
        val none = Fake { if (it.contains("nominatim")) ok("[]") else fail(it) }
        val e = assertThrows(MapsLinkException::class.java) { import(none, "https://www.google.com/maps/dir/47.37,8.54/Bakery/") }
        assertTrue(e.message!!, e.message!!.contains("near the other stops"))
        val nf = assertThrows(MapsLinkException::class.java) { import(Fake { ok("[]") }, "https://www.google.com/maps/dir/Nowhereville/Bern/") }
        assertTrue(nf.message!!, nf.message!!.contains("not found"))
    }

    @Test fun tooManyStops() {
        val u = "https://www.google.com/maps/dir/" + (0..25).joinToString("/") { "47.$it,8.0" } + "/"
        assertThrows(MapsLinkException::class.java) { import(Fake { ok(google) }, u) }
    }

    @Test fun gpxEscapesTheName() {
        val g = GpxWriter.track("A & B <x>", listOf(LatLon(1.0, 2.0), LatLon(1.5, 2.5)))
        assertTrue(g.contains("A &amp; B &lt;x&gt;")); assertEquals(2, GpxRoute.parse(g).size)
    }
}
