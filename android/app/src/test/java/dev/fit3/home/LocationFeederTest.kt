package dev.fit3.home

import dev.fit3.home.map.Fix
import org.junit.Assert.*
import org.junit.Test

class LocationFeederTest {
    private class Handle { var closed = 0; val c = AutoCloseable { closed++ } }

    private class FakeSource(var cache: List<LocationSample> = emptyList()) : LocationSource {
        val updates = Handle(); val coarse = Handle(); var order = ArrayList<String>()
        var onUpdate: ((LocationSample) -> Unit)? = null
        var onCoarse: ((LocationSample) -> Unit)? = null
        var failCache = false; var failUpdates = false
        override fun lastKnown(): List<LocationSample> { order += "cache"; if (failCache) throw SecurityException(); return cache }
        override fun updates(onSample: (LocationSample) -> Unit): AutoCloseable { order += "updates"; if (failUpdates) throw SecurityException(); onUpdate = onSample; return updates.c }
        override fun quickCoarse(onSample: (LocationSample) -> Unit): AutoCloseable { order += "coarse"; onCoarse = onSample; return coarse.c }
    }

    private var now = 1_000_000L
    private val sent = ArrayList<Pair<Fix, Long>>()
    private fun feeder(src: LocationSource, sel: LocationSelection = LocationSelection()) = LocationFeeder(src, sel, { now }) { f, at -> sent += f to at }
    private fun sample(acc: Double, ageMs: Long = 0) = LocationSample(Fix(-23.0, -46.0, acc), now - ageMs)

    @Test fun cachedPositionGoesOutFirstAndAgeMarked() {
        val src = FakeSource(listOf(sample(30.0, 5 * 60_000), sample(2000.0, 20_000)))
        feeder(src).start()
        assertEquals(listOf("cache", "coarse", "updates"), src.order)
        assertTrue(sent.isNotEmpty())
        assertTrue("age widens the radius", sent.first().first.accuracyM > 30.0)
    }

    @Test fun firstFixIsAcceptedWhateverItsAccuracy() {
        val src = FakeSource(); val f = feeder(src); f.start()
        assertTrue(sent.isEmpty())
        src.onCoarse!!(sample(8000.0))
        assertEquals(1, sent.size); assertEquals(8000.0, sent[0].first.accuracyM, 0.0)
        now += 1000; src.onUpdate!!(sample(6.0))   // refinement still goes out
        assertEquals(2, sent.size)
    }

    @Test fun stopCancelsEveryRequestAndIsIdempotent() {
        val src = FakeSource(); val f = feeder(src); f.start(); f.stop(); f.stop()
        assertEquals(1, src.updates.closed); assertEquals(1, src.coarse.closed)
    }

    @Test fun stopBeforeStartNeverStarts() {
        val src = FakeSource(); val f = feeder(src); f.stop(); f.start()
        assertTrue(src.order.isEmpty()); assertFalse(f.started)
    }

    @Test fun failingProvidersDoNotBlockTheOthers() {
        val src = FakeSource(listOf(sample(50.0))).apply { failUpdates = true }
        val f = feeder(src); f.start(); f.stop()
        assertEquals(1, sent.size); assertEquals(1, src.coarse.closed)
        val bad = FakeSource().apply { failCache = true }
        feeder(bad).start(); assertEquals(listOf("cache", "coarse", "updates"), bad.order)
    }

    @Test fun tickFallsBackToTheCacheWhileNothingWasAccepted() {
        val src = FakeSource(); val sel = LocationSelection(); val f = feeder(src, sel); f.start()
        assertTrue(sent.isEmpty())
        src.cache = listOf(sample(100.0, 3 * 60_000)); now += 10_000
        f.tick()
        assertEquals(1, sent.size)
        val n = src.order.count { it == "cache" }; f.tick(); assertEquals(n, src.order.count { it == "cache" })   // accepted: no more polling
    }

    @Test fun tooOldOrFutureReadingsAreIgnored() {
        val src = FakeSource(listOf(sample(10.0, 11 * 60_000), LocationSample(Fix(0.0, 0.0, 5.0), now + 5000)))
        feeder(src).start(); assertTrue(sent.isEmpty())
    }
}
