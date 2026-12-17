package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BandPrepareTest {
    @Test fun oneSteadyTextWhileTheWaitRunsAndOtherHoldersStillShow() {
        assertNull(BandPrepare.shownFor(null))
        var changes = 0
        val l: () -> Unit = { changes++ }
        BandPrepare.listeners.add(l)
        try {
            val r = BandPrepare.during {
                assertEquals(BandPrepare.TEXT, BandPrepare.shownFor(null))
                assertEquals(BandPrepare.TEXT, BandPrepare.shownFor(LinkHolder(MusicIndexFetch.WHO, 1)))
                assertEquals(BandPrepare.TEXT, BandPrepare.shownFor(LinkHolder(MusicTransfer.REFRESH_WHO, 1)))
                assertNull(BandPrepare.shownFor(LinkHolder("To-do sync", 1)))
                BandPrepare.during { assertEquals(BandPrepare.TEXT, BandPrepare.text) }
                assertEquals(BandPrepare.TEXT, BandPrepare.text)          // the inner wait ending does not clear the outer one
                42
            }
            assertEquals(42, r)
            assertNull(BandPrepare.shownFor(null))
            assertEquals(4, changes)
            assertThrows(IllegalStateException::class.java) { BandPrepare.during { error("x") } }
            assertNull(BandPrepare.text)
        } finally { BandPrepare.listeners.remove(l) }
    }
}
