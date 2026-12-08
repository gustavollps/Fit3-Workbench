package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

/** [BandLink.reportRange] / [BandLink.rangeCallback] need the real link held; the test holds BandLink's own gate (private, reached by reflection) with a fake session. */
class BandLinkProgressTest {
    @Suppress("UNCHECKED_CAST")
    private fun <T> holding(work: () -> T): T {
        val f = BandLink::class.java.getDeclaredField("gate").also { it.isAccessible = true }
        val gate = f.get(BandLink) as LinkGate<StringBuilder>
        return gate.run("Test holder", 100, false, false, null, { w -> w(StringBuilder()) }) { work() }
    }
    private fun progress() = BandLink.holder?.progress

    @Test fun mapsDoneOfTotalOntoItsSpanMonotonicallyAndClamps() {
        holding {
            val seen = (0..10).map { BandLink.reportRange(20, 60, it, 10); progress() }
            assertEquals(20, seen.first()); assertEquals(60, seen.last())
            assertEquals(seen, seen.sortedBy { it })
            BandLink.reportRange(20, 60, 5, 10); assertEquals(40, progress())
            BandLink.reportRange(20, 60, 99, 10); assertEquals(60, progress())      // done beyond total
            BandLink.reportRange(20, 60, -4, 10); assertEquals(20, progress())      // negative done
        }
    }

    @Test fun zeroOrNegativeTotalLeavesTheProgressUntouchedAndDoesNotDivideByZero() {
        holding {
            BandLink.reportProgress(33)
            BandLink.reportRange(0, 100, 0, 0); assertEquals(33, progress())
            BandLink.reportRange(0, 100, 5, -1); assertEquals(33, progress())
        }
    }

    @Test fun largeByteCountsDoNotOverflow() {
        holding {
            BandLink.reportRange(0, 100, 2_000_000_000, 2_100_000_000); assertEquals(95, progress())
        }
    }

    @Test fun rangeCallbackReportsItsSpanAndIsIgnoredOutsideASession() {
        BandLink.rangeCallback(10, 50)(1, 2)       // no session: no effect, no failure
        assertNull(progress())
        holding {
            val cb = BandLink.rangeCallback(10, 50)
            cb(0, 4); assertEquals(10, progress())
            cb(2, 4); assertEquals(30, progress())
            cb(4, 4); assertEquals(50, progress())
        }
    }
}
