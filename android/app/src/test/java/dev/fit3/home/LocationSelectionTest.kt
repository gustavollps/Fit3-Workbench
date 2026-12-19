package dev.fit3.home

import dev.fit3.home.map.Fix
import org.junit.Assert.*
import org.junit.Test

class LocationSelectionTest {
    private fun fix(accuracy: Double) = Fix(-23.0, -46.0, accuracy)

    @Test fun approximateFixIsImmediatelyUsableAndRefinedByGps() {
        val selection = LocationSelection()
        assertTrue(selection.offer(fix(2500.0), 100_000, 100_000))
        assertTrue(selection.offer(fix(8.0), 101_000, 101_000))
        assertFalse(selection.offer(fix(500.0), 102_000, 102_000))
        assertTrue(selection.offer(fix(500.0), 116_000, 116_000))
    }

    @Test fun staleOrFutureCacheCannotBeDisplayedAsCurrent() {
        val selection = LocationSelection()
        assertFalse(selection.offer(fix(5.0), 69_999, 100_000))
        assertFalse(selection.offer(fix(5.0), 100_001, 100_000))
        assertFalse(selection.offer(fix(5.0), -1, 100_000))
        assertFalse(selection.hasFreshFix(100_000))
        assertTrue(selection.offer(fix(100.0), 70_000, 100_000))
        assertTrue(selection.hasFreshFix(100_000))
        assertFalse(selection.hasFreshFix(100_001))
    }

    @Test fun olderFixCannotMoveThePositionBackwardsInTime() {
        val selection = LocationSelection()
        assertTrue(selection.offer(fix(300.0), 100_000, 100_000))
        assertFalse(selection.offer(fix(2.0), 99_000, 101_000))
        assertTrue(selection.offer(fix(3.0), 101_000, 101_000))
    }

    @Test fun invalidCoordinatesAndUnknownAccuracyAreRejected() {
        val selection = LocationSelection()
        for (bad in listOf(Fix(Double.NaN, 0.0, 5.0), Fix(91.0, 0.0, 5.0), Fix(0.0, 181.0, 5.0),
            fix(Double.NaN), fix(Double.POSITIVE_INFINITY), fix(-1.0))) {
            assertFalse(selection.offer(bad, 100_000, 100_000))
        }
    }

    @Test fun cachedFixUpToTenMinutesIsAcceptedButNotFresh() {
        val selection = LocationSelection()
        val now = 1_000_000L
        assertFalse(selection.offer(fix(30.0), now - 60_000, now))
        assertTrue(selection.offer(fix(30.0), now - 60_000, now, LocationSelection.CACHED_MAX_AGE_MS))
        assertFalse(LocationSelection().offer(fix(30.0), now - 600_001, now, LocationSelection.CACHED_MAX_AGE_MS))
        assertTrue(selection.hasAny()); assertFalse(selection.hasFreshFix(now))
    }

    @Test fun ageWidensTheAccuracyRadius() {
        assertEquals(20.0, LocationSelection.ageAdjusted(fix(20.0), 10_000).accuracyM, 1e-9)
        assertEquals(20.0 + 2.0 * 90, LocationSelection.ageAdjusted(fix(20.0), 100_000).accuracyM, 1e-9)
    }

    @Test fun usableFixOutlivesTheFreshWindowButNotTheCachedOne() {
        val sel = LocationSelection()
        assertFalse(sel.hasUsableFix(0))
        assertTrue(sel.offer(Fix(1.0, 1.0, 10.0), 100_000, 100_000))
        assertFalse(sel.hasFreshFix(100_000 + LocationSelection.MAX_AGE_MS + 1))
        assertTrue(sel.hasUsableFix(100_000 + LocationSelection.MAX_AGE_MS + 1))
        assertTrue(sel.hasUsableFix(100_000 + LocationSelection.CACHED_MAX_AGE_MS))
        assertFalse(sel.hasUsableFix(100_000 + LocationSelection.CACHED_MAX_AGE_MS + 1))
    }
}
