package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import java.util.TimeZone
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

class LinkGateTest {
    private val utc = TimeZone.getTimeZone("UTC")
    private fun gate(now: () -> Long = { 0L }) = LinkGate<StringBuilder>(now)
    /** Holds the link on its own thread, drains every 5 ms, until [stop]. */
    private class Holder(val gate: LinkGate<StringBuilder>, who: String, drains: Boolean) {
        val files = StringBuilder(); val started = CountDownLatch(1); val stop = AtomicBoolean(false)
        val thread = Thread { gate.run(who, 1000, drains, false, null, { w -> w(files) }) { f -> started.countDown(); while (!stop.get()) { if (drains) gate.drain(f); Thread.sleep(5) } } }.also { it.start(); started.await() }
        fun end() { stop.set(true); thread.join() }
    }

    @Test fun busyMessageNamesTheHolderAndTime() {
        val since = 19L * 3600_000 + 48 * 60_000
        assertEquals("The band link is held by GPS position feed (since 19:48, 12 min)", LinkText.busy(LinkHolder("GPS position feed", since), since + 12 * 60_000 + 5000, utc))
        assertEquals("Band link: held by Tiles (since 19:48, under 1 min)", LinkText.status(LinkHolder("Tiles", since), since + 10_000, utc))
        assertEquals("Band link: free", LinkText.status(null, 0, utc))
        assertEquals("Another band transfer holds the link.", LinkText.busy(null, 0, utc))
    }

    @Test fun holderIsSetWhileHeldAndClearedAfter() {
        var t = 1000L; val g = gate { t }; val seen = ArrayList<LinkHolder?>(); g.listeners += { seen += g.holder }
        assertNull(g.holder); assertFalse(g.busy)
        g.run("Tiles", 100, false, false, null, { w -> w(StringBuilder()) }) { assertEquals(LinkHolder("Tiles", 1000), g.holder); assertTrue(g.busy) }
        assertNull(g.holder); assertFalse(g.busy)
        assertEquals(listOf(LinkHolder("Tiles", 1000), null), seen)
    }

    @Test fun progressBelongsToTheCurrentSessionAndNotifiesListeners() {
        val g = gate(); val seen = ArrayList<Int?>()
        g.listeners += { if (g.holder != null) seen += g.holder!!.progress }
        g.reportProgress(80)
        g.run("Map send", 100, false, false, null, { w -> w(StringBuilder()) }) {
            val other = Thread { g.reportProgress(75) }; other.start(); other.join()
            assertNull(g.holder!!.progress)
            g.reportProgress(40); g.reportProgress(40); g.reportProgress(150); g.reportProgress(null)
        }
        assertEquals(listOf(null, 40, 100, null), seen)
        assertNull(g.holder)
    }

    @Test fun busyCallerFailsWithTheHoldersLabel() {
        val g = gate(); val h = Holder(g, "Map send", false)
        try {
            val e = try { g.run("To-do sync", 50, false, false, null, { w -> w(StringBuilder()) }) { } ; null } catch (e: LinkException) { e }
            assertEquals(SyncError.BAND_BUSY, e!!.kind)
            assertTrue(e.message, e.message!!.startsWith("The band link is held by Map send ("))
        } finally { h.end() }
    }

    @Test fun nonDrainingHolderRefusesViaHolderCallers() {
        val g = gate(); val h = Holder(g, "Map send", false)
        try {
            val e = try { g.run("Home controls result", 50, false, true, "k", { w -> w(StringBuilder()) }) { }; null } catch (e: LinkException) { e }
            assertEquals(SyncError.BAND_BUSY, e!!.kind)
        } finally { h.end() }
    }

    @Test fun drainingHolderRunsAShortJobInsideItsSession() {
        val g = gate(); val h = Holder(g, "GPS position feed", true)
        try {
            val r = g.run("Home controls result", 2000, false, true, "w:/x", { error("must not open its own session") }) { f -> f.append("result"); "ok" }
            assertEquals("ok", r); assertEquals("result", h.files.toString())
            assertEquals("GPS position feed", g.holder!!.label)
        } finally { h.end() }
        assertNull(g.holder)
    }

    @Test fun jobTimesOutWithBusyWhenTheHolderNeverDrains() {
        val g = gate(); val ready = CountDownLatch(1); val release = CountDownLatch(1)
        val t = Thread { g.run("GPS position feed", 100, true, false, null, { w -> w(StringBuilder()) }) { ready.countDown(); release.await() } }.also { it.start() }
        ready.await()
        try {
            val e = try { g.run("Home controls result", 80, false, true, "k", { w -> w(StringBuilder()) }) { "x" }; null } catch (e: LinkException) { e }
            assertEquals(SyncError.BAND_BUSY, e!!.kind); assertTrue(e.message!!.contains("GPS position feed"))
        } finally { release.countDown(); t.join() }
    }

    @Test fun lockFreeCallerRunsNormally() {
        val g = gate(); var opened = 0
        val r = g.run("Home controls result", 10, false, true, "k", { w -> opened++; w(StringBuilder("s")) }) { it.toString() }
        assertEquals("s", r); assertEquals(1, opened)
    }

    @Test fun gpsYieldsAfterCurrentOperationAndResumesAfterOtherSession() {
        val g = gate(); val started = CountDownLatch(1); val finishOperation = CountDownLatch(1)
        val otherStarted = CountDownLatch(1); val finishOther = CountDownLatch(1); val resumed = CountDownLatch(1)
        val events = java.util.Collections.synchronizedList(mutableListOf<String>())
        val gps = Thread {
            try {
                g.run("GPS", 5000, true, false, null, { w -> w(StringBuilder()) }) { f ->
                    events += "gps operation start"; started.countDown(); finishOperation.await()
                    events += "gps operation end"; g.drain(f)
                }
                fail("GPS should yield")
            } catch (_: LinkGate.Yield) { events += "gps yielded" }
            g.run("GPS", 5000, true, false, null, { w -> w(StringBuilder()) }) { events += "gps resumed"; resumed.countDown() }
        }.also { it.start() }
        assertTrue(started.await(1, TimeUnit.SECONDS))
        val other = Thread {
            g.run("Photo", 5000, false, false, null, { w -> w(StringBuilder()) }) {
                events += "photo start"; otherStarted.countDown(); finishOther.await(); events += "photo end"
            }
        }.also { it.start() }
        val deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(1)
        while (g.waitingExclusive == 0 && System.nanoTime() < deadline) Thread.yield()
        assertEquals(1, g.waitingExclusive)
        assertEquals(1L, otherStarted.count)
        finishOperation.countDown(); assertTrue(otherStarted.await(2, TimeUnit.SECONDS))
        assertEquals(1L, resumed.count)
        finishOther.countDown(); assertTrue(resumed.await(2, TimeUnit.SECONDS))
        gps.join(); other.join()
        assertTrue(events.indexOf("gps operation end") < events.indexOf("photo start"))
        assertTrue(events.indexOf("photo end") < events.indexOf("gps resumed"))
        assertNull(g.holder)
    }

    @Test fun cancelledWaiterDoesNotCauseLaterYield() {
        val g = gate(); val ready = CountDownLatch(1); val proceed = CountDownLatch(1)
        val result = java.util.concurrent.atomic.AtomicReference<Throwable?>()
        val gps = Thread {
            try { g.run("GPS", 1000, true, false, null, { w -> w(StringBuilder()) }) { f -> ready.countDown(); proceed.await(); g.drain(f) } }
            catch (e: Throwable) { result.set(e) }
        }.also { it.start() }
        assertTrue(ready.await(1, TimeUnit.SECONDS))
        val other = Thread { try { g.run("Photo", 50, false, false, null, { w -> w(StringBuilder()) }) {} } catch (_: LinkException) {} }.also { it.start() }
        other.join(); assertEquals(0, g.waitingExclusive)
        proceed.countDown(); gps.join(); assertNull(result.get())
    }

    @Test fun newestJobWithTheSameKeyWinsAndBothCallersGetItsResult() {
        val q = JobQueue<StringBuilder>(); q.open()
        val a = q.submit("k", { it.append("a"); "a" })!!; val b = q.submit("k", { it.append("b"); "b" })!!; val c = q.submit("other", { it.append("c"); "c" })!!
        assertEquals(2, q.size)
        val f = StringBuilder(); q.drain(f)
        assertEquals("bc", f.toString())
        assertEquals("b", a.result.get(1, TimeUnit.SECONDS)); assertEquals("b", b.result.get(1, TimeUnit.SECONDS)); assertEquals("c", c.result.get())
    }

    @Test fun closedQueueTakesNothingAndClosingFailsPendingJobs() {
        val q = JobQueue<StringBuilder>()
        assertNull(q.submit("k") { 1 })
        q.open(); val j = q.submit("k") { 1 }!!; q.close()
        assertTrue(runCatching { j.result.get() }.exceptionOrNull()!!.cause is JobQueue.HolderEnded)
        assertNull(q.submit("k") { 1 })
    }

    @Test fun aFailingJobGoesToItsCallerAndTheRestStillRun() {
        val q = JobQueue<StringBuilder>(); q.open()
        val bad = q.submit(null) { throw IllegalStateException("x") }!!; val good = q.submit(null) { it.append("g"); 1 }!!
        val f = StringBuilder(); q.drain(f)
        assertTrue(bad.result.isCompletedExceptionally); assertEquals(1, good.result.get()); assertEquals("g", f.toString())
    }

    @Test fun anIoFailureEndsTheDrainAndPropagatesToTheHolder() {
        val q = JobQueue<StringBuilder>(); q.open()
        val bad = q.submit(null) { throw java.io.IOException("broken") }!!; val next = q.submit(null) { 2 }!!
        assertThrows(java.io.IOException::class.java) { q.drain(StringBuilder()) }
        assertTrue(bad.result.isCompletedExceptionally); assertFalse(next.result.isDone); assertEquals(1, q.size)
    }

    @Test fun feedDrainsBetweenOperationsNotInsideThem() {
        val clk = longArrayOf(0); val b = MockBand(); val log = ArrayList<String>()
        val files = BandFiles(b.input, b.output) { clk[0] += it }
        val route = listOf(dev.fit3.home.map.LatLon(47.0, 8.0), dev.fit3.home.map.LatLon(47.01, 8.0))
        val f = PosFeed(ReplaySource(route), { clk[0] }, { clk[0] += it }, { clk[0] >= 3000 }, {}, 1000, listOf(1000), { null }, { log += "drain@${b.files[dev.fit3.home.map.MapPos.PATH]?.size}" }, mapForSession = { FeedMap(route.first(), route, 111) })
        f.session(files)
        assertTrue(log.size >= 10)
    }

    @Test fun statusAndBusyTextsIncludeTheHolderProgressOnlyWhenKnown() {
        val since = 19L * 3600_000 + 48 * 60_000; val now = since + 12 * 60_000
        assertEquals("Band link: held by Map send 42% (since 19:48, 12 min)", LinkText.status(LinkHolder("Map send", since, 42), now, utc))
        assertEquals("The band link is held by Map send 0% (since 19:48, 12 min)", LinkText.busy(LinkHolder("Map send", since, 0), now, utc))
        assertEquals("Band link: held by Map send 100% (since 19:48, 12 min)", LinkText.status(LinkHolder("Map send", since, 100), now, utc))
        assertEquals("Band link: held by Map send (since 19:48, 12 min)", LinkText.status(LinkHolder("Map send", since, null), now, utc))
        assertEquals("The band link is held by Map send (since 19:48, 12 min)", LinkText.busy(LinkHolder("Map send", since), now, utc))
    }

    @Test fun aFreshHolderStartsWithoutProgressEvenAfterAnEarlierSessionReportedSome() {
        val g = gate()
        g.run("Tiles", 100, false, false, null, { w -> w(StringBuilder()) }) { assertNull(g.holder!!.progress); g.reportProgress(70) }
        g.run("Tiles", 100, false, false, null, { w -> w(StringBuilder()) }) { assertNull(g.holder!!.progress) }
    }

    @Test fun progressIsClampedAtBothEndsAndIgnoredOutsideASession() {
        val g = gate(); val seen = ArrayList<Int?>()
        g.listeners += { seen += g.holder?.progress }
        g.reportProgress(10)      // nobody holds the link: no holder, no notification
        assertTrue(seen.isEmpty())
        g.run("Map send", 100, false, false, null, { w -> w(StringBuilder()) }) {
            g.reportProgress(-5); assertEquals(0, g.holder!!.progress)
            g.reportProgress(101); assertEquals(100, g.holder!!.progress)
        }
    }

    @Test fun aBusyCallerIsToldTheHoldersPercent() {
        val g = gate(); val reported = CountDownLatch(1); val release = CountDownLatch(1)
        val t = Thread { g.run("Map send", 1000, false, false, null, { w -> w(StringBuilder()) }) { g.reportProgress(40); reported.countDown(); release.await() } }.also { it.start() }
        assertTrue(reported.await(5, TimeUnit.SECONDS))
        try {
            val e = try { g.run("To-do sync", 20, false, false, null, { w -> w(StringBuilder()) }) { }; null } catch (e: LinkException) { e }
            assertEquals(SyncError.BAND_BUSY, e!!.kind)
            assertTrue(e.message, e.message!!.startsWith("The band link is held by Map send 40% ("))
        } finally { release.countDown(); t.join() }
    }
}
