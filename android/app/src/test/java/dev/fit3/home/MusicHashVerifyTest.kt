package dev.fit3.home

import java.io.ByteArrayInputStream
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import java.util.zip.CRC32
import org.junit.Assert.*
import org.junit.Test

/** A band result image as watch/musichash.h builds it: entries (slot, status, stored bytes or null), DONE carries size + SHA-256. */
internal fun bandHashResult(token: ByteArray, entries: List<Triple<Int, MusicHashVerify.Status, ByteArray?>>): ByteArray {
    val r = ByteArray(MusicHashVerify.RESULT_BYTES)
    "MHSH".toByteArray().copyInto(r); r[4] = 1; r[5] = entries.size.toByte(); token.copyInto(r, 8)
    val le = ByteBuffer.wrap(r).order(ByteOrder.LITTLE_ENDIAN)
    entries.forEachIndexed { i, (slot, status, data) ->
        val at = MusicHashVerify.RESULT_HEADER + i * MusicHashVerify.ENTRY_BYTES
        r[at] = slot.toByte(); r[at + 1] = status.ordinal.toByte()
        if (status == MusicHashVerify.Status.DONE) { le.putInt(at + 4, data!!.size); MessageDigest.getInstance("SHA-256").digest(data).copyInto(r, at + 8) }
    }
    if (entries.all { it.second == MusicHashVerify.Status.DONE || it.second == MusicHashVerify.Status.FAILED }) r[6] = MusicHashVerify.FLAG_COMPLETE.toByte()
    le.putInt(r.size - 4, CRC32().apply { update(r, 0, r.size - 4) }.value.toInt())
    return r
}

/**
 * Decodes the bytes produced by the band codec host test (watch/tests/musichash_test.c).
 * Line 1 is the request, line 2 the result. Regenerate after an intended format change, from the
 * repo root: `make -C watch test` (builds build/watch/musichash_test), then
 * `build/watch/musichash_test watch/tests/musichash_interop.hex --write`.
 */
class MusicHashVerifyTest {
    private val token = byteArrayOf(0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88.toByte())
    private val pattern = ByteArray(5000) { ((it * 37 + 11) and 255).toByte() }
    private fun sha(b: ByteArray) = MessageDigest.getInstance("SHA-256").digest(b)

    private fun fixture(): List<ByteArray> {
        val root = generateSequence(File(System.getProperty("user.dir")).absoluteFile) { it.parentFile }
            .first { File(it, "watch/tests/musichash_interop.hex").isFile }
        return File(root, "watch/tests/musichash_interop.hex").readLines().filter { it.isNotBlank() }
            .map { line -> line.trim().chunked(2).map { it.toInt(16).toByte() }.toByteArray() }
    }
    private fun reseal(p: ByteArray): ByteArray {
        ByteBuffer.wrap(p).order(ByteOrder.LITTLE_ENDIAN).putInt(p.size - 4, CRC32().apply { update(p, 0, p.size - 4) }.value.toInt())
        return p
    }
    private fun expected() = mapOf(
        3 to MusicHashVerify.Expected(5000, sha(pattern)),
        0 to MusicHashVerify.Expected(3, sha("abc".toByteArray())),
        254 to MusicHashVerify.Expected(10, sha(ByteArray(10))),
        17 to MusicHashVerify.Expected(10, sha(ByteArray(10))),
        9 to MusicHashVerify.Expected(10, sha(ByteArray(10))),
        42 to MusicHashVerify.Expected(10, sha(ByteArray(10))),
    )

    @Test fun requestMatchesBandFixture() {
        assertArrayEquals(fixture()[0], MusicHashVerify.buildRequest(token, listOf(3, 0, 254, 17, 9)))
        assertEquals(20, MusicHashVerify.buildRequest(token, emptyList()).size)
        assertEquals(52, MusicHashVerify.buildRequest(token, (0 until 32).toList()).size)
        assertThrows(IllegalArgumentException::class.java) { MusicHashVerify.buildRequest(token, (0 until 33).toList()) }
        assertThrows(IllegalArgumentException::class.java) { MusicHashVerify.buildRequest(token, listOf(1, 1)) }
        assertThrows(IllegalArgumentException::class.java) { MusicHashVerify.buildRequest(token, listOf(255)) }
        assertThrows(IllegalArgumentException::class.java) { MusicHashVerify.buildRequest(ByteArray(7), listOf(1)) }
    }

    @Test fun decodesBandResult() {
        val result = fixture()[1]
        assertEquals(MusicHashVerify.RESULT_BYTES, result.size)
        val ok = MusicHashVerify.decode(result, token) as MusicHashVerify.Decoded.Ok
        assertFalse(ok.result.complete)
        assertEquals(listOf(3, 0, 254, 17, 9), ok.result.entries.map { it.slot })
        assertEquals(MusicHashVerify.Entry(3, MusicHashVerify.Status.DONE, 5000, sha(pattern)), ok.result.entries[0])
        assertEquals("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", ok.result.entries[1].digestHex)
        assertEquals(listOf(MusicHashVerify.Status.DONE, MusicHashVerify.Status.DONE, MusicHashVerify.Status.FAILED,
            MusicHashVerify.Status.BUSY, MusicHashVerify.Status.PENDING), ok.result.entries.map { it.status })
    }

    @Test fun verifyClassifiesEverySlot() {
        val v = MusicHashVerify.verify(expected(), fixture()[1], token) as MusicHashVerify.Verification.Checked
        assertEquals(MusicHashVerify.SlotOutcome.Verified, v.slots[3])
        assertEquals(MusicHashVerify.SlotOutcome.Verified, v.slots[0])
        assertEquals(MusicHashVerify.SlotOutcome.BandFailed, v.slots[254])
        assertEquals(MusicHashVerify.SlotOutcome.Missing(MusicHashVerify.Status.BUSY), v.slots[17])
        assertEquals(MusicHashVerify.SlotOutcome.Missing(MusicHashVerify.Status.PENDING), v.slots[9])
        assertEquals(MusicHashVerify.SlotOutcome.Missing(null), v.slots[42])
        assertFalse(v.allVerified)
        assertEquals(setOf(254), v.failed.keys)
    }

    @Test fun mismatchesAreFailuresAndShowBothSides() {
        val wrongSize = mapOf(3 to MusicHashVerify.Expected(4999, sha(pattern)))
        val v1 = MusicHashVerify.verify(wrongSize, fixture()[1], token) as MusicHashVerify.Verification.Checked
        assertEquals(MusicHashVerify.SlotOutcome.SizeMismatch(4999, 5000), v1.slots[3])
        val other = sha("abd".toByteArray())
        val v2 = MusicHashVerify.verify(mapOf(0 to MusicHashVerify.Expected(3, other)), fixture()[1], token) as MusicHashVerify.Verification.Checked
        val m = v2.slots[0] as MusicHashVerify.SlotOutcome.DigestMismatch
        assertEquals("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", m.actualHex)
        assertEquals(64, m.expectedHex.length)
        assertEquals(setOf(0), v2.failed.keys)
    }

    @Test fun rejectsForeignTokenAndTornFiles() {
        val result = fixture()[1]
        assertEquals(MusicHashVerify.Verification.ForeignToken, MusicHashVerify.verify(expected(), result, ByteArray(8)))
        val torn = result.copyOf().also { it[100] = (it[100].toInt() xor 1).toByte() }
        assertEquals(MusicHashVerify.Verification.Torn, MusicHashVerify.verify(expected(), torn, token))
        assertEquals(MusicHashVerify.Verification.Torn, MusicHashVerify.verify(expected(), result.copyOf(result.size - 1), token))
        assertEquals(MusicHashVerify.Verification.Torn, MusicHashVerify.verify(expected(), null, token))
        // Torn token bytes with a stale CRC are torn, not foreign.
        val tornToken = result.copyOf().also { it[9] = 0 }
        assertEquals(MusicHashVerify.Verification.Torn, MusicHashVerify.verify(expected(), tornToken, token))
        // Structurally invalid but freshly sealed: duplicate slot, bad status, nonzero unused entry.
        val dup = result.copyOf().also { it[16 + 40] = 3 }
        assertEquals(MusicHashVerify.Decoded.Torn, MusicHashVerify.decode(reseal(dup), token))
        val status = result.copyOf().also { it[16 + 4 * 40 + 1] = 9 }
        assertEquals(MusicHashVerify.Decoded.Torn, MusicHashVerify.decode(reseal(status), token))
        val unused = result.copyOf().also { it[16 + 6 * 40] = 1 }
        assertEquals(MusicHashVerify.Decoded.Torn, MusicHashVerify.decode(reseal(unused), token))
    }

    @Test fun hashingStreamMeasuresTheWritePass() {
        val h = MusicHashVerify.HashingInputStream(ByteArrayInputStream(pattern))
        val copy = h.readBytes()
        assertArrayEquals(pattern, copy)
        val e = h.expected()
        assertEquals(5000L, e.size)
        assertArrayEquals(sha(pattern), e.sha256)
        val m = MusicHashVerify.measure(ByteArrayInputStream("abc".toByteArray()))
        assertEquals(3L, m.size)
        assertArrayEquals(sha("abc".toByteArray()), m.sha256)
    }

    // ---- batch requests and the end-of-batch wait ----
    private class Clock { var t = 0L; val sleeps = ArrayList<Long>(); fun now() = t; fun sleep(ms: Long) { sleeps += ms; t += ms } }
    private val id = byteArrayOf(1, 2, 3, 4)
    private fun ex(b: ByteArray) = MusicHashVerify.Expected(b.size.toLong(), sha(b))
    private val songA = ByteArray(3000) { (it * 3).toByte() }
    private val songB = ByteArray(5000) { (it * 5).toByte() }

    @Test fun batchRequestsAreCumulativeWithBatchIdAndSequence() {
        val b = MusicHashVerify.Batch(id)
        val r1 = b.add(7, ex(songA)) { songA.inputStream() }
        val r2 = b.add(3, ex(songB)) { songB.inputStream() }
        assertArrayEquals(MusicHashVerify.buildRequest(id + byteArrayOf(1, 0, 0, 0), listOf(7)), r1)
        assertArrayEquals(MusicHashVerify.buildRequest(id + byteArrayOf(2, 0, 0, 0), listOf(7, 3)), r2)
        assertTrue(b.owns(b.token(1)) && b.owns(b.token(2)))
        assertFalse(b.owns(b.token(3)) || b.owns(b.token(0)) || b.owns(byteArrayOf(9, 2, 3, 4, 1, 0, 0, 0)))
        assertThrows(IllegalArgumentException::class.java) { b.add(7, ex(songA)) { songA.inputStream() } }
        val full = MusicHashVerify.Batch(id); for (s in 0 until MusicHashVerify.MAX_SLOTS) full.add(s, ex(songA)) { songA.inputStream() }
        assertTrue(full.full)
        assertThrows(IllegalArgumentException::class.java) { MusicHashVerify.Batch(ByteArray(4)) }
        assertFalse(MusicHashVerify.Batch.create().owns(b.token(1)))
    }

    @Test fun settleUsesEarlierRequestResultsAndWaitsForTheLast() {
        val b = MusicHashVerify.Batch(id); b.add(7, ex(songA)) { songA.inputStream() }; b.add(3, ex(songB)) { songB.inputStream() }
        val c = Clock(); var reads = 0
        val first = bandHashResult(b.token(1), listOf(Triple(7, MusicHashVerify.Status.DONE, songA)))
        val last = bandHashResult(b.token(2), listOf(Triple(7, MusicHashVerify.Status.DONE, songA), Triple(3, MusicHashVerify.Status.DONE, songB)))
        val out = MusicHashVerify.settle(b, { reads++; if (reads < 3) first else last }, c::now, c::sleep)
        assertEquals(mapOf(7 to MusicHashVerify.SlotOutcome.Verified, 3 to MusicHashVerify.SlotOutcome.Verified), out)
        assertEquals(3, reads)
    }

    @Test fun settleGivesUpQuicklyWithoutAnyAnswer() {
        val b = MusicHashVerify.Batch(id); b.add(7, ex(songA)) { songA.inputStream() }
        val c = Clock(); val foreign = bandHashResult(byteArrayOf(9, 9, 9, 9, 1, 0, 0, 0), listOf(Triple(7, MusicHashVerify.Status.DONE, songA)))
        val out = MusicHashVerify.settle(b, { foreign }, c::now, c::sleep)
        assertEquals(MusicHashVerify.SlotOutcome.Missing(null), out[7])
        assertTrue(c.t >= MusicHashVerify.Settle.FIRST_ANSWER_MS && c.t < MusicHashVerify.Settle.FIRST_ANSWER_MS + MusicHashVerify.Settle.POLL_MS)
        val c2 = Clock(); MusicHashVerify.settle(b, { null }, c2::now, c2::sleep); assertEquals(c.t, c2.t)
    }

    @Test fun settleStopsOnStallAfterAcknowledgement() {
        val b = MusicHashVerify.Batch(id); b.add(7, ex(songA)) { songA.inputStream() }
        val c = Clock(); val ack = bandHashResult(b.token(1), listOf(Triple(7, MusicHashVerify.Status.PENDING, null)))
        val out = MusicHashVerify.settle(b, { ack }, c::now, c::sleep)
        assertEquals(0, MusicHashVerify.Settle.rank(out.getValue(7)))   // PENDING: not answered, read back
        val stall = MusicHashVerify.Settle.stallMs(songA.size.toLong())
        assertTrue(c.t >= stall && c.t < stall + MusicHashVerify.Settle.POLL_MS)
        assertEquals(MusicHashVerify.Settle.STALL_CAP_MS, MusicHashVerify.Settle.stallMs(1L shl 32))
    }

    @Test fun settleEndsAtOnceOnBusyFailedAndMismatch() {
        val b = MusicHashVerify.Batch(id)
        b.add(1, ex(songA)) { songA.inputStream() }; b.add(2, ex(songA)) { songA.inputStream() }; b.add(3, ex(songA)) { songA.inputStream() }
        val res = bandHashResult(b.token(3), listOf(Triple(1, MusicHashVerify.Status.BUSY, null), Triple(2, MusicHashVerify.Status.FAILED, null), Triple(3, MusicHashVerify.Status.DONE, songB)))
        val c = Clock(); val out = MusicHashVerify.settle(b, { res }, c::now, c::sleep)
        assertEquals(0L, c.t)
        assertEquals(MusicHashVerify.SlotOutcome.Missing(MusicHashVerify.Status.BUSY), out[1])
        assertEquals(MusicHashVerify.SlotOutcome.BandFailed, out[2])
        assertEquals(MusicHashVerify.SlotOutcome.SizeMismatch(3000, 5000), out[3])
    }

    @Test fun settleCountsTheAckWaitFromTheFirstRequest() {
        val b = MusicHashVerify.Batch(id); val c = Clock(); c.sleep(200_000)
        b.add(7, ex(songA), c.now() - 100_000) { songA.inputStream() }   // written well before the settle began
        val t0 = c.now(); MusicHashVerify.settle(b, { null }, c::now, c::sleep)
        val waited = c.now() - t0
        assertTrue(waited >= MusicHashVerify.Settle.MIN_ACK_MS && waited < MusicHashVerify.Settle.MIN_ACK_MS + MusicHashVerify.Settle.POLL_MS)
    }

    @Test fun settleWaitsFullAckWhenRequestWasJustWritten() {
        val b = MusicHashVerify.Batch(id); val c = Clock(); c.sleep(100_000)
        b.add(7, ex(songA), c.now()) { songA.inputStream() }
        val t0 = c.now(); MusicHashVerify.settle(b, { null }, c::now, c::sleep)
        assertTrue(c.now() - t0 >= MusicHashVerify.Settle.FIRST_ANSWER_MS)
    }

    @Test fun settleWaitsOutAParkedEngine() {   // Music closed: the band answers on its next heartbeat (20 s) plus one 10 s poll
        val b = MusicHashVerify.Batch(id); val c = Clock(); c.sleep(100_000)
        b.add(7, ex(songA), c.now()) { songA.inputStream() }
        val t0 = c.now(); val done = bandHashResult(b.token(1), listOf(Triple(7, MusicHashVerify.Status.DONE, songA)))
        val out = MusicHashVerify.settle(b, { if (c.now() - t0 >= 32_000L) done else null }, c::now, c::sleep)
        assertEquals(MusicHashVerify.SlotOutcome.Verified, out[7])
        assertTrue(MusicHashVerify.Settle.FIRST_ANSWER_MS > 20_000L + 10_000L)
    }

    @Test fun reissueKeepsTheSlotsUnderANewSequence() {
        val b = MusicHashVerify.Batch(id); b.add(7, ex(songA)) { songA.inputStream() }; b.add(3, ex(songB)) { songB.inputStream() }
        assertArrayEquals(MusicHashVerify.buildRequest(id + byteArrayOf(3, 0, 0, 0), listOf(7, 3)), b.reissue())
        assertTrue(b.owns(b.token(3)) && b.owns(b.token(1)))
        assertThrows(IllegalArgumentException::class.java) { MusicHashVerify.Batch(id).reissue() }
    }

    @Test fun settleResendsTheRequestWhileTheBandIsSilent() {
        val b = MusicHashVerify.Batch(id); b.add(7, ex(songA), 0L) { songA.inputStream() }
        val c = Clock(); val sent = ArrayList<ByteArray>()
        MusicHashVerify.settle(b, { null }, c::now, c::sleep, reissue = { sent += it })
        assertEquals((MusicHashVerify.Settle.FIRST_ANSWER_MS / MusicHashVerify.Settle.REISSUE_MS).toInt(), sent.size)
        sent.forEachIndexed { i, r -> assertArrayEquals(MusicHashVerify.buildRequest(b.token(2 + i), listOf(7)), r) }
    }

    private class Popup(val readBackAt: Long = Long.MAX_VALUE, val now: () -> Long) : MusicHashVerify.NoAnswer {
        var shown = 0; var closed = 0
        override fun show() { shown++ }
        override fun readBack() = now() >= readBackAt
        override fun close() { closed++ }
    }

    @Test fun popupWaitsForAnEngineOpenedLaterAndClosesOnItsAnswer() {
        val b = MusicHashVerify.Batch(id); b.add(7, ex(songA), 0L) { songA.inputStream() }
        val c = Clock(); var latest = b.token(1); val popup = Popup(now = c::now)
        // Music is opened at 100 s: the fresh engine notes the token it finds and answers only a later one.
        var noted: ByteArray? = null
        val read: () -> ByteArray? = {
            if (c.now() >= 100_000L && noted == null) noted = latest
            if (noted != null && !latest.contentEquals(noted)) bandHashResult(latest, listOf(Triple(7, MusicHashVerify.Status.DONE, songA))) else null
        }
        val out = MusicHashVerify.settle(b, read, c::now, c::sleep, reissue = { latest = it.copyOfRange(4, 12) }, noAnswer = popup)
        assertEquals(MusicHashVerify.SlotOutcome.Verified, out[7])
        assertEquals(1, popup.shown); assertEquals(1, popup.closed)
        assertTrue(c.now() in 100_000L..100_000L + MusicHashVerify.Settle.REISSUE_MS + MusicHashVerify.Settle.POLL_MS)
    }

    @Test fun popupReadBackOrTheCapEndsTheWait() {
        val b = MusicHashVerify.Batch(id); b.add(7, ex(songA), 0L) { songA.inputStream() }
        val c = Clock(); val chosen = Popup(readBackAt = 50_000L, now = c::now)
        assertEquals(MusicHashVerify.SlotOutcome.Missing(null), MusicHashVerify.settle(b, { null }, c::now, c::sleep, noAnswer = chosen)[7])
        assertTrue(c.now() in 50_000L..50_000L + MusicHashVerify.Settle.POLL_MS); assertEquals(1, chosen.closed)
        val c2 = Clock(); val ignored = Popup(now = c2::now)
        MusicHashVerify.settle(b, { null }, c2::now, c2::sleep, noAnswer = ignored)
        val cap = MusicHashVerify.Settle.FIRST_ANSWER_MS + MusicHashVerify.Settle.NO_ANSWER_MAX_MS
        assertTrue(c2.now() in cap..cap + 2 * MusicHashVerify.Settle.POLL_MS); assertEquals(1, ignored.shown); assertEquals(1, ignored.closed)
    }
}
