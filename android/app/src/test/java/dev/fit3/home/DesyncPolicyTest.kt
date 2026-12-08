package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class DesyncPolicyTest {
    private val t0 = 1_800_000_000_000L
    private fun flagged(section: BandSection = BandSection.MUSIC, at: Long = t0) = DesyncPolicy.flag(DesyncPolicy.State(), section, at, "slot 3 changed")

    @Test fun flagAndClear() {
        val s = flagged()
        assertEquals("slot 3 changed", s.flags.getValue(BandSection.MUSIC).reason)
        assertTrue(DesyncPolicy.clear(s, BandSection.MUSIC).flags.isEmpty())
        assertSame(s, DesyncPolicy.clear(s, BandSection.MAPS))      // nothing to clear: the same state
    }

    @Test fun flaggingAgainKeepsTheFirstTimeAndTheFailureCountButTakesTheNewReason() {
        var s = flagged()
        s = DesyncPolicy.failed(s, BandSection.MUSIC, t0 + 1000, "band busy", auto = false)
        s = DesyncPolicy.flag(s, BandSection.MUSIC, t0 + 5000, "newer reason")
        val f = s.flags.getValue(BandSection.MUSIC)
        assertEquals(t0, f.since); assertEquals(1, f.failures); assertEquals("newer reason", f.reason)
    }

    @Test fun firstAutomaticCheckWaitsForTheSettlingTime() {
        val s = flagged()
        assertEquals(t0 + DesyncPolicy.SETTLE_MS, DesyncPolicy.nextAutoAt(s, BandSection.MUSIC))
        assertTrue(DesyncPolicy.due(s, t0 + DesyncPolicy.SETTLE_MS - 1).isEmpty())
        assertEquals(listOf(BandSection.MUSIC), DesyncPolicy.due(s, t0 + DesyncPolicy.SETTLE_MS))
        assertNull(DesyncPolicy.nextAutoAt(DesyncPolicy.State(), BandSection.MUSIC))      // not flagged: never due
    }

    @Test fun aFailedAutomaticAttemptIsRateLimitedWithGrowingBackoffUpToTheCap() {
        var s = flagged()
        var now = t0 + DesyncPolicy.SETTLE_MS
        var expectedWait = DesyncPolicy.RATE_MS
        repeat(8) {
            s = DesyncPolicy.failed(s, BandSection.MUSIC, now, "no answer", auto = true)
            assertEquals(now + expectedWait, DesyncPolicy.nextAutoAt(s, BandSection.MUSIC))
            assertTrue(DesyncPolicy.due(s, now + expectedWait - 1).isEmpty())
            now += expectedWait
            assertEquals(listOf(BandSection.MUSIC), DesyncPolicy.due(s, now))
            expectedWait = (expectedWait * 2).coerceAtMost(DesyncPolicy.MAX_BACKOFF_MS)
        }
        assertEquals(DesyncPolicy.MAX_BACKOFF_MS, DesyncPolicy.backoff(50))
        assertEquals("no answer", s.flags.getValue(BandSection.MUSIC).error)
    }

    @Test fun aManualFailureKeepsTheNoteButDoesNotSpendTheAutomaticAttempt() {
        val s = DesyncPolicy.failed(flagged(), BandSection.MUSIC, t0 + 10, "x", auto = false)
        assertTrue(s.lastAuto.isEmpty())
        assertEquals(t0 + DesyncPolicy.SETTLE_MS, DesyncPolicy.nextAutoAt(s, BandSection.MUSIC))
    }

    @Test fun theAttemptTimeOutlivesTheFlagSoAFlagRightAfterASuccessfulCheckCannotLoop() {
        val checkedAt = t0 + DesyncPolicy.SETTLE_MS
        var s = DesyncPolicy.succeededAuto(flagged(), BandSection.MUSIC, checkedAt)
        assertTrue(s.flags.isEmpty())
        s = DesyncPolicy.flag(s, BandSection.MUSIC, checkedAt + 1000, "again")
        assertEquals(checkedAt + DesyncPolicy.RATE_MS, DesyncPolicy.nextAutoAt(s, BandSection.MUSIC))      // not 30 s after the new flag
        assertTrue(DesyncPolicy.due(s, checkedAt + DesyncPolicy.RATE_MS - 1).isEmpty())
    }

    @Test fun dueListsTheOldestFlagFirstAndEachSectionHasItsOwnClock() {
        var s = flagged(BandSection.MAPS, t0 + 50_000)
        s = DesyncPolicy.flag(s, BandSection.MUSIC, t0, "m")
        s = DesyncPolicy.succeededAuto(DesyncPolicy.flag(s, BandSection.APPS, t0 + 1, "a"), BandSection.APPS, t0 + 2).let { DesyncPolicy.flag(it, BandSection.APPS, t0 + 3, "a again") }
        val at = t0 + 100_000
        assertEquals(listOf(BandSection.MUSIC, BandSection.MAPS), DesyncPolicy.due(s, at))      // apps was checked a moment ago: not yet
    }

    @Test fun storedStateRoundTripsAndGarbageIsAnEmptyState() {
        var s = flagged(); s = DesyncPolicy.flag(s, BandSection.TILES, t0 + 5, "pc tool")
        s = DesyncPolicy.failed(s, BandSection.TILES, t0 + 9, "no answer", auto = true)
        assertEquals(s, DesyncPolicy.decode(DesyncPolicy.encode(s)))
        assertEquals(DesyncPolicy.State(), DesyncPolicy.decode(null))
        assertEquals(DesyncPolicy.State(), DesyncPolicy.decode("not json"))
        assertEquals(DesyncPolicy.State(), DesyncPolicy.decode("""{"flags":{"unknown":{"since":1}}}"""))
    }

    @Test fun warningNamesTheSectionAndWhatIsBeingDone() {
        val s = DesyncPolicy.failed(flagged(BandSection.MAPS), BandSection.MAPS, t0, "no answer", auto = true).let { DesyncPolicy.flag(it, BandSection.MUSIC, t0, "m") }
        val all = BandSection.values().toSet()
        assertNull(DesyncPolicy.warning(DesyncPolicy.State(), all, emptySet()))
        assertNull(DesyncPolicy.warning(s, setOf(BandSection.APPS), emptySet()))      // another screen's section: no chip here
        val text = DesyncPolicy.warning(s, all, setOf(BandSection.MUSIC))!!
        assertTrue(text, "The music list may be out of date. Checking…" in text)
        assertTrue(text, "The map slot names may be out of date. The last check failed (no answer)" in text)
        assertTrue("It will be checked when the band is free." in DesyncPolicy.warning(s, setOf(BandSection.MUSIC), emptySet())!!)
    }
}
