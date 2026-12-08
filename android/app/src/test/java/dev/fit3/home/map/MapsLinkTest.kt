package dev.fit3.home.map

import org.junit.Assert.*
import org.junit.Test

class MapsLinkTest {
    private fun at(s: Stop) = (s as Stop.At).p

    @Test fun extractsTheAddressFromSharedText() {
        assertEquals("https://maps.app.goo.gl/abc123", MapsLink.extractUrl("Route to Bern https://maps.app.goo.gl/abc123"))
        assertEquals("https://www.google.com/maps/dir/a/b", MapsLink.extractUrl("  (https://www.google.com/maps/dir/a/b). "))
        assertNull(MapsLink.extractUrl("no link here"))
    }

    @Test fun recognisesShortAndGoogleHosts() {
        assertTrue(MapsLink.isShort("https://maps.app.goo.gl/xyz")); assertTrue(MapsLink.isShort("https://goo.gl/maps/xyz"))
        assertFalse(MapsLink.isShort("https://www.google.com/maps/dir/a/b"))
        assertTrue(MapsLink.isGoogleMaps("https://www.google.com/maps/dir/a/b")); assertTrue(MapsLink.isGoogleMaps("https://www.google.ch/maps/dir/a/b"))
        assertTrue(MapsLink.isGoogleMaps("https://maps.google.com/?saddr=a&daddr=b"))
        assertFalse(MapsLink.isGoogleMaps("https://www.google.com/search?q=maps")); assertFalse(MapsLink.isGoogleMaps("https://evil.example/maps/dir/a/b"))
    }

    @Test fun coordinatesInThePath() {
        val r = MapsLink.parse("https://www.google.com/maps/dir/47.3769,8.5417/46.9480,+7.4474/@47.1,8.0,9z/data=!3m1!4b1!4m2!4m1!3e2")
        assertEquals(2, r.stops.size)
        assertEquals(47.3769, at(r.stops[0]).lat, 1e-9); assertEquals(8.5417, at(r.stops[0]).lon, 1e-9)
        assertEquals(7.4474, at(r.stops[1]).lon, 1e-9)
        assertEquals(TravelMode.WALK, r.mode)
    }

    @Test fun namesUseTheExactCoordinatesFromTheDataPart() {
        val u = "https://www.google.com/maps/dir/Zurich,+Switzerland/Bern,+Switzerland/@47.1,8.0,9z/data=!3m1!4b1!4m14!4m13!1m5!1m1!1s0x479aa0b0:0x1!2m2!1d8.5416!2d47.3768!1m5!1m1!1s0x478e39c:0x2!2m2!1d7.4474!2d46.948!3e1"
        val r = MapsLink.parse(u)
        assertEquals(47.3768, at(r.stops[0]).lat, 1e-9); assertEquals(8.5416, at(r.stops[0]).lon, 1e-9)
        assertEquals(46.948, at(r.stops[1]).lat, 1e-9)
        assertEquals(TravelMode.BIKE, r.mode)
    }

    /** A synthetic link: the named place's position is kept as !8m2!3d<lat>!4d<lon>, the coordinate stop has no block data. */
    @Test fun namedPlaceUsesThe3d4dPositionOfItsOwnBlock() {
        val u = "https://www.google.com/maps/dir/47.3769,8.5417/Bern/data=!4m12!4m11!1m1!4e1!1m5!1m4!1s0x478e39c:0x2!8m2!3d46.948!4d7.4474!2m1!11b1!3e0"
        val r = MapsLink.parse(u)
        assertEquals(2, r.stops.size)
        assertEquals(47.3769, at(r.stops[0]).lat, 1e-9)
        assertEquals(46.948, at(r.stops[1]).lat, 1e-9); assertEquals(7.4474, at(r.stops[1]).lon, 1e-9)
        assertEquals(TravelMode.CAR, r.mode)
    }

    @Test fun blockWithoutPositionLeavesTheNameForLookup() {
        val r = MapsLink.parse("https://www.google.com/maps/dir/47.0,8.0/Bakery/data=!4m7!4m6!1m1!4e1!1m2!1m1!1s0x1:0x2!3e2")
        assertEquals(Stop.Named("Bakery"), r.stops[1])
        assertEquals(listOf(null, null), MapsLink.stopBlocks("!4m7!4m6!1m1!4e1!1m2!1m1!1s0x1:0x2!3e2"))
    }

    @Test fun namesWithoutDataStayNamed() {
        val r = MapsLink.parse("https://www.google.com/maps/dir/Zurich,+Switzerland/Bern,+Switzerland/")
        assertEquals(listOf(Stop.Named("Zurich, Switzerland"), Stop.Named("Bern, Switzerland")), r.stops)
        assertNull(r.mode)
    }

    @Test fun mixedNamesAndCoordinates() {
        val r = MapsLink.parse("https://www.google.com/maps/dir/Zurich/47.0,8.0/Bern/")
        assertEquals(3, r.stops.size)
        assertTrue(r.stops[0] is Stop.Named); assertEquals(47.0, at(r.stops[1]).lat, 1e-9)
    }

    @Test fun apiForm() {
        val r = MapsLink.parse("https://www.google.com/maps/dir/?api=1&origin=47.0%2C8.0&destination=Bern%2C+Switzerland&waypoints=46.5%2C7.5%7C46.6%2C7.6&travelmode=bicycling")
        assertEquals(4, r.stops.size)
        assertEquals(46.6, at(r.stops[2]).lat, 1e-9)
        assertEquals(Stop.Named("Bern, Switzerland"), r.stops[3])
        assertEquals(TravelMode.BIKE, r.mode)
    }

    @Test fun queryParameterForm() {
        val r = MapsLink.parse("https://maps.google.com/?saddr=47.0,8.0&daddr=46.0,7.0+to:45.0,6.0&dirflg=w")
        assertEquals(3, r.stops.size); assertEquals(45.0, at(r.stops[2]).lat, 1e-9); assertEquals(TravelMode.WALK, r.mode)
    }

    @Test fun refusesWhatIsNotARoute() {
        for (u in listOf("https://www.google.com/maps/place/Bern/@46.9,7.4,12z", "https://www.google.com/maps/@46.9,7.4,12z", "https://www.google.com/maps/dir/Bern/",
            "https://www.google.com/maps/dir//Bern/", "https://example.com/maps/dir/a/b", "https://www.google.com/maps/dir/?api=1&destination=Bern"))
            assertThrows(u, MapsLinkException::class.java) { MapsLink.parse(u) }
    }
}
