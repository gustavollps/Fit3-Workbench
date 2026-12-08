package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import java.io.IOException

class SyncModelTest {
    @Test fun idleRequestStartsAndDeliversOneResult() {
        val c = SyncCoordinator<String>(); val log = ArrayList<Pair<SyncStatus, List<String>>>()
        assertEquals(SyncCoordinator.Start.STARTED, c.request("a"))
        c.drive({ SyncStatus.done(2, 5, "ok") }) { s, who -> log += s to who }
        assertEquals(listOf(SyncPhase.SYNCING, SyncPhase.DONE), log.map { it.first.state })
        assertEquals(listOf("a"), log[1].second); assertFalse(c.isRunning())
    }
    @Test fun requestsDuringARunCoalesceIntoOneMoreRun() {
        val c = SyncCoordinator<String>(); val log = ArrayList<Pair<SyncStatus, List<String>>>(); var runs = 0
        c.request("a")
        c.drive({
            runs++
            if (runs == 1) { assertEquals(SyncCoordinator.Start.QUEUED, c.request("b")); assertEquals(SyncCoordinator.Start.QUEUED, c.request("c")) }
            SyncStatus.done(runs, 0, "")
        }) { s, who -> log += s to who }
        assertEquals(2, runs)
        assertEquals(listOf(SyncPhase.SYNCING, SyncPhase.DONE, SyncPhase.SYNCING, SyncPhase.DONE), log.map { it.first.state })
        assertEquals(listOf("a"), log[1].second)                 // the first run answers only who asked before it
        assertEquals(listOf("b", "c"), log[3].second)            // the rerun answers the queued ones, once
        assertFalse(c.isRunning()); assertEquals(SyncCoordinator.Start.STARTED, c.request(null))
    }
    @Test fun aThrowBecomesAnErrorAndTheCoordinatorRecovers() {
        val c = SyncCoordinator<String>(); val log = ArrayList<SyncStatus>()
        c.request("a")
        c.drive({ throw SourceException("Unlock the phone, then sync again.", SyncError.PHONE_LOCKED) }) { s, _ -> log += s }
        assertEquals(SyncError.PHONE_LOCKED, log.last().error); assertEquals(SyncPhase.ERROR, log.last().state)
        assertFalse(c.isRunning())
    }
    @Test fun exceptionsMapToProtocolErrors() {
        assertEquals(SyncError.BLUETOOTH_OFF, SyncErrors.classify(LinkException(SyncError.BLUETOOTH_OFF, "x")).error)
        assertEquals(SyncError.TIMEOUT, SyncErrors.classify(LinkException(SyncError.TIMEOUT, "x")).error)
        assertEquals(SyncError.BAND_UNREACHABLE, SyncErrors.classify(LinkException(SyncError.BAND_UNREACHABLE, "x")).error)
        assertEquals(SyncError.PERMISSION, SyncErrors.classify(SecurityException("p")).error)
        assertEquals(SyncError.DENIED, SyncErrors.classify(SourceException("not installed")).error)
        assertEquals(SyncError.BAND_ERROR, SyncErrors.classify(BandFiles.BandException("crc")).error)
        assertEquals(SyncError.BAND_ERROR, SyncErrors.classify(IOException("reset")).error)
        assertEquals(SyncError.BAND_ERROR, SyncErrors.classify(IllegalStateException("x")).error)
    }
}
