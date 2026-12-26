package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class ResultRelayTest {
    private var file = ByteArray(48)
    private val writes = java.util.concurrent.LinkedBlockingQueue<Int>()     // device 1's status in each write
    private val relay = ResultRelay({ d, s -> file = BandResult.record(file, d, s) }, { file })
    private fun serve(linger: Boolean = true, contended: () -> Boolean = { false }) = relay.serve(linger, contended) { writes.add(it[1].toInt()) }

    @Test fun phoneThenOutcomeInOneSession() {
        val r = relay.received(1)
        val session = Thread { serve() }.apply { start() }
        assertEquals(Protocol.PHONE, writes.poll(5, java.util.concurrent.TimeUnit.SECONDS))
        relay.finish(r, 1, Protocol.ACCEPTED)
        session.join(5_000); assertFalse(session.isAlive)
        assertEquals(listOf(Protocol.ACCEPTED), writes.toList())
        assertEquals(2, file[0].toInt()); assertFalse(relay.hasWork)
    }

    @Test fun outcomeBeforeTheLinkIsUpSkipsTheInterim() {
        relay.finish(relay.received(1), 1, 3)
        serve()
        assertEquals(listOf(3), writes.toList()); assertEquals(1, file[0].toInt())
    }

    @Test fun neverWaitsInsideAnotherHolderOrWhenTheLinkIsWanted() {
        val r = relay.received(1)
        serve(linger = false)
        assertEquals(listOf(Protocol.PHONE), writes.toList())
        serve(contended = { true })                                          // returns although the command is open
        relay.finish(r, 1, 5); assertTrue(relay.hasWork); serve()
        assertEquals(listOf(Protocol.PHONE, 5), writes.toList())
    }

    @Test fun failedWriteIsSentByTheNextSession() {
        val r = relay.received(1)
        assertThrows(java.io.IOException::class.java) { relay.serve(true, { false }) { throw java.io.IOException() } }
        relay.finish(r, 1, 5); serve()
        assertEquals(listOf(5), writes.toList())
    }

    @Test fun cancelledCommandEndsTheSession() {
        relay.cancel(relay.received(1)); assertFalse(relay.hasWork); serve()
        assertTrue(writes.isEmpty())
    }
}
