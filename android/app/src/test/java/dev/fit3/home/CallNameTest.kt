package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class CallNameTest {
    private fun decode(path: String): String {
        assertTrue(path.startsWith(CallName.PREFIX))
        val tail = path.removePrefix(CallName.PREFIX)
        assertTrue(tail, tail.matches(Regex("[A-Za-z0-9_-]*")))
        return String(java.util.Base64.getUrlDecoder().decode(tail), Charsets.UTF_8)
    }

    @Test fun asciiAccentsAndEmojiRoundTrip() {
        assertEquals("/user/cn/QW5h", CallName.path("Ana"))
        for (name in listOf("Ana", "João Ávila", "Mum ❤️", "👨‍👩‍👧 family", "??>>~~")) assertEquals(name, decode(CallName.path(name)))
    }
    @Test fun emptyNameClears() {
        assertEquals("/user/cn/", CallName.path(""))
        assertEquals("/user/cn/", CallName.path(null))
    }
    @Test fun capsAt59BytesWithoutSplittingACodePoint() {
        assertEquals("a".repeat(59), decode(CallName.path("a".repeat(59))))
        assertEquals("a".repeat(59), decode(CallName.path("a".repeat(60))))
        assertEquals("a".repeat(58), decode(CallName.path("a".repeat(58) + "é")))
        assertEquals("a".repeat(55) + "😀", decode(CallName.path("a".repeat(55) + "😀x")))
        assertEquals("a".repeat(56), decode(CallName.path("a".repeat(56) + "😀")))
        assertEquals(9 + 79, CallName.path("é".repeat(10) + "a".repeat(59)).length)
    }

    // --- the send state ---
    private val s = CallNameState()
    private fun attempt(now: Long): CallNameState.Op {
        assertEquals(CallNameState.Step.Attempt, s.step(now))
        return s.begin(now)!!
    }
    private fun ok(now: Long) = attempt(now).also { s.delivered(it) }

    @Test fun sendsOncePerCallAndNameThenClearsOnce() {
        assertEquals(CallNameState.Step.Idle, s.step(0))
        s.ring("k", "Ana", 0)
        assertEquals("Ana", ok(0).name)
        s.ring("k", "Ana", 1_000); s.ring("k", null, 2_000)
        assertTrue(s.step(2_000) is CallNameState.Step.Sleep)
        s.end("k")
        assertTrue(ok(3_000).clear)
        assertEquals(CallNameState.Step.Idle, s.step(3_000))
        s.ring("k", "Ana", 4_000)                                  // the next call with the same name is sent again
        assertEquals("Ana", ok(4_000).name)
    }

    @Test fun busyThenSuccessWithBoundedBackoff() {
        s.ring("k", "Ana", 0)
        var now = 0L
        for (wait in listOf(1_000L, 2_000L, 4_000L, 4_000L)) {
            s.failed(s.current(now)!!, now)                        // link busy: nothing was written
            assertEquals(CallNameState.Step.Sleep(wait), s.step(now))
            now += wait
        }
        assertEquals("Ana", ok(now).name)
    }

    @Test fun callEndingDuringRetryStopsAndNeedsNoClear() {
        s.ring("k", "Ana", 0)
        s.failed(s.current(0)!!, 0)
        s.end("k")
        assertEquals(CallNameState.Step.Idle, s.step(500))
        assertNull(s.begin(500))
        assertFalse(s.wanted(500))
    }

    @Test fun nameChangeIsSentAndUnnamedUpdateKeepsTheName() {
        s.ring("k", null, 0)
        assertTrue(s.step(0) is CallNameState.Step.Sleep)          // no name yet: nothing to say
        s.ring("k", "+55 11 9", 100); ok(100)
        s.ring("k", "Ana", 200)
        assertEquals("Ana", ok(200).name)
    }

    @Test fun newCallSupersedesAPendingClear() {
        s.ring("a", "Ana", 0); ok(0)
        s.end("a")
        s.failed(attempt(100).also { assertTrue(it.clear) }, 100)
        s.ring("b", "Bia", 200)
        assertEquals("Bia", ok(200).name)                          // at once, not after the clear's backoff
        assertTrue(s.step(5_000) is CallNameState.Step.Sleep)      // and no clear while it rings
    }

    @Test fun aLateClearBecomesTheNewNameWhenItIsWritten() {
        s.ring("a", "Ana", 0); ok(0)
        s.end("a")
        assertEquals(CallNameState.Step.Attempt, s.step(10))       // the worker opens a session for the clear
        s.ring("b", "Bia", 20)                                     // a new call before the request is written
        assertEquals("Bia", s.begin(30)!!.name)
    }

    @Test fun aNewCallWithoutNameClearsTheOldOne() {
        s.ring("a", "Ana", 0); ok(0)
        s.end("a"); s.ring("b", null, 10)
        assertTrue(ok(10).clear)
    }

    @Test fun nameDeliveredAfterItsCallEndedIsCleared() {
        s.ring("a", "Ana", 0)
        val op = attempt(0)
        s.end("a"); s.delivered(op)
        assertTrue(ok(100).clear)
        assertEquals(CallNameState.Step.Idle, s.step(100))
    }

    @Test fun uncertainDeliveryIsClearedAfterTheCall() {
        s.ring("a", "Ana", 0)
        s.failed(attempt(0), 0)                                    // written, never answered
        s.end("a")
        assertTrue(ok(10).clear)
        assertEquals(CallNameState.Step.Idle, s.step(10))
    }

    @Test fun stopsAtTheTimeLimit() {
        s.ring("k", "Ana", 0)
        var now = 0L
        while (s.step(now) != CallNameState.Step.Idle && now < CallNameState.LIMIT_MS) {
            if (s.step(now) == CallNameState.Step.Attempt) s.failed(s.current(now)!!, now)
            now += 500
            s.ring("k", "Ana", now)                                // still ringing
        }
        assertFalse(s.wanted(CallNameState.LIMIT_MS))
        assertNull(s.begin(CallNameState.LIMIT_MS))
        assertTrue(s.step(CallNameState.LIMIT_MS) is CallNameState.Step.Sleep)
        s.end("k")
        assertEquals(CallNameState.Step.Idle, s.step(CallNameState.LIMIT_MS))   // nothing was written: no clear
    }

    @Test fun anUnansweredClearIsGivenUpAfterTheLimit() {
        s.ring("a", "Ana", 0); ok(0); s.end("a")
        s.failed(attempt(1_000), 1_000)
        assertEquals(CallNameState.Step.Idle, s.step(1_000 + CallNameState.LIMIT_MS))
    }

    @Test fun aCallWhoseRemovalIsNeverSeenExpiresAndIsCleared() {
        s.ring("a", "Ana", 0); ok(0)
        assertEquals(CallNameState.Step.Sleep(CallNameState.RING_TTL_MS), s.step(0))
        assertTrue(ok(CallNameState.RING_TTL_MS).clear)
    }

    // --- the exchange with the band, and what it records ---
    @Test fun sendsOneReadWritesNothingAndNeverTracesTheName() {
        for ((name, phone) in listOf("Ana" to false, "Ana" to true, "a".repeat(59) to false, "" to false)) {
            val band = MockBand()
            val trace = ArrayList<String>()
            val files = BandFiles(band.input, band.output) { }.also { it.trace = { line -> trace += line } }
            val path = CallName.path(name, phone)
            files.sendCallName(path)
            assertEquals(listOf("061$path\u0000".take(40)), band.log)
            assertTrue(band.files.isEmpty())
            val all = trace.joinToString("\n")
            assertTrue(all, all.contains(if (phone) "061/user/cp/…" else "061/user/cn/…"))
            if (name.isNotEmpty()) {
                assertFalse(all.contains(path.drop(CallName.PREFIX.length).take(4)))
                assertFalse(all.contains(path.take(12).toByteArray().joinToString(" ") { "%02x".format(it) }))
            }
            assertNotNull(files.trace)                             // restored for the rest of the session
        }
    }
    @Test fun anUnexpectedReplyFailsWithoutNamingThePath() {
        val band = MockBand(readReplyOverride = "OOPS!")
        val trace = ArrayList<String>()
        val files = BandFiles(band.input, band.output) { }.also { it.trace = { line -> trace += line } }
        val error = assertThrows(BandFiles.BandException::class.java) { files.sendCallName(CallName.path("Ana")) }
        assertFalse((error.message!! + trace.joinToString()).contains("QW5h"))
    }
    @Test fun refusesAnyOtherPath() {
        val files = BandFiles(MockBand().input, MockBand().output) { }
        for (path in listOf("/user/x", "/user/cn/../x", "/user/cn/a b"))
            assertThrows(IllegalArgumentException::class.java) { files.sendCallName(path) }
    }

    @Test fun aPhoneCallHasItsOwnPathAndTheClearIsShared() {
        assertEquals("/user/cp/QW5h", CallName.path("Ana", phone = true))
        assertEquals("/user/cn/", CallName.path("", phone = true))
        s.ring("p", "Ana", 0, phone = true)
        assertTrue(ok(0).phone)
        s.ring("w", "Ana", 10)                                     // a WhatsApp call from the same person: another page, sent again
        assertFalse(ok(10).phone)
        s.end("w"); s.end("p"); assertTrue(ok(20).clear)
    }
}
