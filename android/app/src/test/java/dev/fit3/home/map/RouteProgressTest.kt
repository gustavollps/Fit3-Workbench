package dev.fit3.home.map

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class RouteProgressTest {
    private val frame = LocalFrame(LatLon(48.0, 11.0))
    private fun ll(x: Double, y: Double) = frame.toLatLon(Pt(x, y))
    private fun route(vararg p: Pair<Int, Int>) = p.map { ll(it.first.toDouble(), it.second.toDouble()) }
    private fun RouteProgress.at(x: Double, y: Double, acc: Double = 5.0): Progress {
        val l = ll(x, y)
        return update(Fix(l.lat, l.lon, acc))!!
    }

    @Test fun straight() {
        val rp = RouteProgress(route(0 to 0, 1000 to 0))
        assertEquals(1000.0, rp.totalM, 0.5)
        val p = rp.at(500.0, 10.0)
        assertEquals(500.0, p.alongM, 0.5)
        assertEquals(50, p.percent)
        assertEquals(10.0, p.offRouteM, 0.5)
        assertEquals(500.0, p.remainingM, 0.5)
        assertEquals(500.0, p.nearestX, 0.5)
    }

    @Test fun lShape() {
        val rp = RouteProgress(route(0 to 0, 500 to 0, 500 to 500))
        assertEquals(750.0, rp.at(510.0, 250.0).alongM, 0.5)
        assertEquals(75, rp.last!!.percent)
    }

    @Test fun startAndEnd() {
        val rp = RouteProgress(route(0 to 0, 1000 to 0))
        assertEquals(0, rp.at(-20.0, 0.0).percent)
        assertEquals(0.0, rp.last!!.alongM, 1e-6)
        assertEquals(100, rp.at(500.0, 0.0).let { rp.at(1000.0, 0.0) }.percent)
        assertEquals(100, rp.at(1030.0, 0.0).percent)
        assertEquals(0.0, rp.last!!.remainingM, 1e-6)
    }

    @Test fun outAndBackDoesNotJump() {
        val rp = RouteProgress(route(0 to 0, 1000 to 0, 0 to 0))
        var x = 0.0
        while (x <= 1000.0) { rp.at(x, 3.0); x += 50.0 }
        x = 950.0
        while (x >= 500.0) {
            val p = rp.at(x, -3.0)
            assertEquals(2000.0 - x, p.alongM, 10.0)
            x -= 50.0
        }
        assertEquals(1500.0, rp.last!!.alongM, 10.0)
    }

    @Test fun crossingDoesNotJump() {
        // Figure with a crossing at (500,0): along 500 and along 2500.
        val rp = RouteProgress(route(0 to 0, 1000 to 0, 1000 to 500, 500 to 500, 500 to -500))
        var x = 0.0
        while (x <= 480.0) { rp.at(x, 0.0); x += 40.0 }
        assertEquals(500.0, rp.at(500.0, 0.0).alongM, 1.0)
        // Walk on to the second pass.
        var a = 500.0
        while (a < 2400.0) {
            a += 80.0
            val pt = pointAt(a)
            assertEquals(a, rp.at(pt.x, pt.y).alongM, 1.0)
        }
        assertEquals(2500.0, rp.at(500.0, 0.0).alongM, 100.0)
        assertTrue(rp.last!!.alongM > 2300.0)
    }

    private fun pointAt(a: Double): Pt = when {
        a <= 1000 -> Pt(a, 0.0)
        a <= 1500 -> Pt(1000.0, a - 1000)
        a <= 2000 -> Pt(1000 - (a - 1500), 500.0)
        else -> Pt(500.0, 500 - (a - 2000))
    }

    @Test fun loop() {
        val rp = RouteProgress(route(0 to 0, 250 to 0, 250 to 250, 0 to 250, 0 to 0))
        assertEquals(1000.0, rp.totalM, 0.5)
        var a = 0.0
        while (a <= 900.0) {
            val p = pointAt2(a)
            assertEquals(a, rp.at(p.x, p.y).alongM, 1.0)
            a += 50.0
        }
        // Near the start again after finishing the loop: must stay at the end, not jump to 0.
        assertTrue(rp.at(5.0, 5.0).alongM > 900.0)
    }

    private fun pointAt2(a: Double): Pt = when {
        a <= 250 -> Pt(a, 0.0)
        a <= 500 -> Pt(250.0, a - 250)
        a <= 750 -> Pt(250 - (a - 500), 250.0)
        else -> Pt(0.0, 250 - (a - 750))
    }

    @Test fun noisyFixes() {
        val rp = RouteProgress(route(0 to 0, 3000 to 0))
        var seed = 12345L
        fun noise(): Double { seed = (seed * 1103515245L + 12345L) and 0x7fffffffL; return (seed % 1600) / 100.0 - 8.0 }
        var prev = 0.0
        var truth = 0.0
        while (truth < 2900.0) {
            truth += 15.0
            val p = rp.at(truth + noise(), noise())
            assertEquals(truth, p.alongM, 10.0)
            assertTrue(p.alongM > prev - 20.0)
            prev = p.alongM
        }
    }

    @Test fun firstFixMidRoute() {
        val rp = RouteProgress(route(0 to 0, 4000 to 0))
        assertEquals(2700.0, rp.at(2700.0, 20.0).alongM, 0.5)
        assertEquals(68, rp.last!!.percent)
    }

    @Test fun lostThenRecovered() {
        val rp = RouteProgress(route(0 to 0, 5000 to 0))
        rp.at(100.0, 0.0)
        for (i in 1..4) {
            val p = rp.at(3000.0, 0.0)
            assertTrue(p.alongM < 1200.0)
            assertTrue(p.offRouteM > 100.0)
        }
        val p = rp.at(3000.0, 0.0)
        assertEquals(3000.0, p.alongM, 0.5)
        assertEquals(0.0, p.offRouteM, 0.5)
    }

    @Test fun lostAndStayingOffRouteDoesNotJump() {
        val rp = RouteProgress(route(0 to 0, 5000 to 0))
        rp.at(100.0, 0.0)
        repeat(10) { rp.at(3000.0, 800.0) }
        assertTrue(rp.last!!.alongM < 1200.0)
    }

    @Test fun badAccuracyIgnored() {
        val rp = RouteProgress(route(0 to 0, 1000 to 0))
        assertNull(rp.update(Fix(ll(500.0, 0.0).lat, ll(500.0, 0.0).lon, 80.0)))
        assertNull(rp.last)
        rp.at(100.0, 0.0)
        val l = ll(900.0, 0.0)
        assertNull(rp.update(Fix(l.lat, l.lon, 51.0)))
        assertEquals(100.0, rp.last!!.alongM, 0.5)
        assertNotNull(rp.update(Fix(l.lat, l.lon, 50.0)))
    }
}
