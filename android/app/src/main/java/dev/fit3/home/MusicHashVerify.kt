package dev.fit3.home

import java.io.FilterInputStream
import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import java.util.zip.CRC32

/**
 * Phone side of the batch hash check (band codec: watch/musichash.h). The phone writes a
 * request naming slots, the band hashes each stored file to its own EOF and publishes a
 * result with the size it measured. Formats: docs/band-data-paths.md, "Batch hash request and result".
 * Pure Kotlin: no Android dependencies.
 */
object MusicHashVerify {
    const val REQUEST_PATH = "/user/musicrefresh.bin"
    const val RESULT_PATH = "/user/musichash.bin"
    const val TOKEN_BYTES = 8
    const val MAX_SLOTS = 32
    const val REQUEST_HEADER = 16
    const val RESULT_HEADER = 16
    const val ENTRY_BYTES = 40
    const val DIGEST_BYTES = 32
    const val RESULT_BYTES = RESULT_HEADER + MAX_SLOTS * ENTRY_BYTES + 4
    const val FLAG_COMPLETE = 1
    private val REQUEST_MAGIC = "MRF2".toByteArray(Charsets.US_ASCII)
    private val RESULT_MAGIC = "MHSH".toByteArray(Charsets.US_ASCII)
    private const val RESULT_VERSION = 1

    enum class Status { PENDING, DONE, FAILED, BUSY }

    class Entry(val slot: Int, val status: Status, val size: Long, val digest: ByteArray) {
        val digestHex: String get() = digest.toHex()
        override fun equals(other: Any?) = other is Entry && slot == other.slot && status == other.status &&
            size == other.size && digest.contentEquals(other.digest)
        override fun hashCode() = (slot * 31 + status.hashCode()) * 31 + digest.contentHashCode()
        override fun toString() = "Entry(slot=$slot, status=$status, size=$size, sha256=$digestHex)"
    }

    class Result(val token: ByteArray, val complete: Boolean, val entries: List<Entry>)

    sealed class Decoded {
        data class Ok(val result: Result) : Decoded()
        /** Valid file from another request: do not use it; wait or rewrite the request. */
        object ForeignToken : Decoded()
        /** Wrong length, magic, structure or CRC (e.g. read during the band's write): retry the read. */
        object Torn : Decoded()
    }

    class Expected(val size: Long, val sha256: ByteArray) {
        init { require(size >= 0 && sha256.size == DIGEST_BYTES) }
    }

    sealed class SlotOutcome {
        object Verified : SlotOutcome()
        /** A failure, never a fallback. */
        data class SizeMismatch(val expected: Long, val actual: Long) : SlotOutcome()
        /** A failure, never a fallback. */
        data class DigestMismatch(val expectedHex: String, val actualHex: String) : SlotOutcome()
        /** The band could not read the stored file to EOF (open or read error, size changed). Not a content mismatch: the upload flow
         *  reads such a slot back ([MusicTransfer.settleBatch]); the full read-back stays the authority. */
        object BandFailed : SlotOutcome()
        /** Entry absent, PENDING or BUSY: not checked yet; the caller falls back to read-back. */
        data class Missing(val status: Status?) : SlotOutcome()
    }

    sealed class Verification {
        data class Checked(val slots: Map<Int, SlotOutcome>) : Verification() {
            val allVerified: Boolean get() = slots.values.all { it == SlotOutcome.Verified }
            val failed: Map<Int, SlotOutcome> get() = slots.filterValues {
                it is SlotOutcome.SizeMismatch || it is SlotOutcome.DigestMismatch || it == SlotOutcome.BandFailed
            }
        }
        object ForeignToken : Verification()
        object Torn : Verification()
    }

    fun buildRequest(token: ByteArray, slots: List<Int>): ByteArray {
        require(token.size == TOKEN_BYTES) { "Token must be $TOKEN_BYTES bytes" }
        require(slots.size <= MAX_SLOTS && slots.distinct().size == slots.size && slots.all { it in 0 until 255 }) {
            "At most $MAX_SLOTS unique slots below 255"
        }
        val n = REQUEST_HEADER + slots.size + 4
        val out = ByteArray(n)
        REQUEST_MAGIC.copyInto(out, 0)
        token.copyInto(out, 4)
        out[12] = slots.size.toByte()
        slots.forEachIndexed { i, s -> out[REQUEST_HEADER + i] = s.toByte() }
        putCrc(out)
        return out
    }

    fun decode(bytes: ByteArray?, token: ByteArray): Decoded {
        require(token.size == TOKEN_BYTES)
        if (bytes == null || bytes.size != RESULT_BYTES) return Decoded.Torn
        val le = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        val crc = CRC32().apply { update(bytes, 0, RESULT_BYTES - 4) }.value
        if (crc != (le.getInt(RESULT_BYTES - 4).toLong() and 0xffffffffL)) return Decoded.Torn
        val count = bytes[5].toInt() and 255
        if (!bytes.copyOfRange(0, 4).contentEquals(RESULT_MAGIC) || (bytes[4].toInt() and 255) != RESULT_VERSION ||
            count > MAX_SLOTS || bytes[7].toInt() != 0) return Decoded.Torn
        val entries = ArrayList<Entry>(count)
        for (i in 0 until MAX_SLOTS) {
            val at = RESULT_HEADER + i * ENTRY_BYTES
            if (i >= count) {
                if ((at until at + ENTRY_BYTES).any { bytes[it].toInt() != 0 }) return Decoded.Torn
                continue
            }
            val slot = bytes[at].toInt() and 255
            val statusCode = bytes[at + 1].toInt() and 255
            if (slot >= 255 || statusCode >= Status.values().size || bytes[at + 2].toInt() != 0 || bytes[at + 3].toInt() != 0) return Decoded.Torn
            val status = Status.values()[statusCode]
            val size = le.getInt(at + 4).toLong() and 0xffffffffL
            val digest = bytes.copyOfRange(at + 8, at + ENTRY_BYTES)
            if (status != Status.DONE && (size != 0L || digest.any { it.toInt() != 0 })) return Decoded.Torn
            if (entries.any { it.slot == slot }) return Decoded.Torn
            entries += Entry(slot, status, size, digest)
        }
        val complete = (bytes[6].toInt() and FLAG_COMPLETE) != 0
        // Token last: a torn file is retried, an intact file from another request is reported as foreign.
        if (!bytes.copyOfRange(8, 8 + TOKEN_BYTES).contentEquals(token)) return Decoded.ForeignToken
        return Decoded.Ok(Result(token.copyOf(), complete, entries))
    }

    fun verify(expected: Map<Int, Expected>, result: ByteArray?, token: ByteArray): Verification =
        when (val d = decode(result, token)) {
            Decoded.Torn -> Verification.Torn
            Decoded.ForeignToken -> Verification.ForeignToken
            is Decoded.Ok -> {
                val bySlot = d.result.entries.associateBy { it.slot }
                Verification.Checked(expected.mapValues { (slot, want) ->
                    val e = bySlot[slot]
                    if (e == null) SlotOutcome.Missing(null) else when (e.status) {
                        Status.PENDING, Status.BUSY -> SlotOutcome.Missing(e.status)
                        Status.FAILED -> SlotOutcome.BandFailed
                        Status.DONE -> when {
                            e.size != want.size -> SlotOutcome.SizeMismatch(want.size, e.size)
                            !e.digest.contentEquals(want.sha256) -> SlotOutcome.DigestMismatch(want.sha256.toHex(), e.digestHex)
                            else -> SlotOutcome.Verified
                        }
                    }
                })
            }
        }

    /** Wraps the upload source so the same read pass that writes the file also hashes it. */
    class HashingInputStream(input: InputStream) : FilterInputStream(input) {
        private val md = MessageDigest.getInstance("SHA-256")
        var size = 0L
            private set
        override fun read(): Int {
            val b = super.read()
            if (b >= 0) { md.update(b.toByte()); size++ }
            return b
        }
        override fun read(b: ByteArray, off: Int, len: Int): Int {
            val n = super.read(b, off, len)
            if (n > 0) { md.update(b, off, n); size += n }
            return n
        }
        override fun skip(n: Long): Long = throw UnsupportedOperationException("Skipping would leave bytes unhashed")
        override fun markSupported() = false
        override fun mark(readlimit: Int) {}
        override fun reset() { throw UnsupportedOperationException("Mark/reset would hash bytes twice") }
        /** Call once, after the whole stream was consumed. */
        fun expected(): Expected = Expected(size, md.digest())
    }

    const val BATCH_ID_BYTES = 4

    /**
     * One upload queue's cumulative requests. Token = batch id (4 random bytes) + request sequence (u32 LE, from 1): the band
     * carries DONE entries only within the same batch id (watch/musichash.h `mh_res_carry`), so a slot named in a batch must not be
     * rewritten until that batch is settled. Every request names all slots written in the batch so far (at most [MAX_SLOTS]).
     */
    class Batch(private val id: ByteArray) {
        init { require(id.size == BATCH_ID_BYTES && id.any { it.toInt() != 0 }) }
        class Pending(val slot: Int, val expected: Expected, val source: () -> InputStream)
        private val items = LinkedHashMap<Int, Pending>()
        var seq = 0
            private set
        val slots: List<Int> get() = items.keys.toList()
        val pending: Collection<Pending> get() = items.values
        val isEmpty: Boolean get() = items.isEmpty()
        val full: Boolean get() = items.size >= MAX_SLOTS
        /** Wall-clock time the first request was written (a negative value: not recorded), so the wait for the band's first answer counts from it. */
        var firstRequestAt = -1L
            private set
        fun token(seq: Int = this.seq): ByteArray = id + ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putInt(seq).array()
        /** Records a written slot; returns the next request to write to [REQUEST_PATH]. */
        fun add(slot: Int, expected: Expected, at: Long = -1L, source: () -> InputStream): ByteArray {
            require(!full && slot !in items) { "slot already in this batch or batch full" }
            if (firstRequestAt < 0 && at >= 0) firstRequestAt = at
            items[slot] = Pending(slot, expected, source); seq++
            return buildRequest(token(), slots)
        }
        /** A result for one of this batch's requests (an earlier request's results are as good: no slot is rewritten in a batch). */
        fun owns(token: ByteArray): Boolean {
            if (token.size != TOKEN_BYTES || !token.copyOf(BATCH_ID_BYTES).contentEquals(id)) return false
            val s = ByteBuffer.wrap(token, BATCH_ID_BYTES, 4).order(ByteOrder.LITTLE_ENDIAN).int
            return s in 1..seq
        }
        companion object {
            fun create(random: java.util.Random = java.security.SecureRandom()): Batch {
                val id = ByteArray(BATCH_ID_BYTES)
                do { random.nextBytes(id) } while (id.all { it.toInt() == 0 })
                return Batch(id)
            }
        }
    }

    /**
     * Phone wait for the band's results at the end of a batch. Timeouts are inference from one band run (0.93 MB/s hash rate,
     * docs/verification/music.md) and the band's poll cadence (watch/musichash.h): nothing here is measured end to end.
     */
    object Settle {
        /** No result of this batch at all within this time: an engine that does not answer (old build, playing, foreground): read back. Covers one slow poll (10 s). */
        const val ACK_MS = 15_000L
        /** The least wait for a first answer when the first request was written long before the settle began (the band polls its request file every 10 s). */
        const val MIN_ACK_MS = 5_000L
        const val POLL_MS = 1_500L
        /** Assumed band hash rate floor, about a quarter of the one measured rate. */
        const val BYTES_PER_MS = 200L
        /** The band's own per-slot deadline (`MH_SLOT_TIMEOUT_MS`, 120 s) plus [ACK_MS]. */
        const val STALL_CAP_MS = 135_000L
        fun stallMs(largestUnresolved: Long): Long = minOf(STALL_CAP_MS, ACK_MS + largestUnresolved / BYTES_PER_MS)
        /** 0 = nothing yet, 1 = the band gave the slot up (BUSY: read back), 2 = final answer. */
        fun rank(o: SlotOutcome): Int = when (o) {
            is SlotOutcome.Missing -> if (o.status == Status.BUSY) 1 else 0
            else -> 2
        }
    }

    /** The token a whole-length result file carries, or null. */
    fun resultToken(bytes: ByteArray?): ByteArray? = if (bytes != null && bytes.size == RESULT_BYTES) bytes.copyOfRange(8, 8 + TOKEN_BYTES) else null

    /**
     * Polls [read] until every slot of [batch] has an answer, the band never answered ([Settle.ACK_MS]) or stopped making progress
     * ([Settle.stallMs]). Returns the best outcome per slot: Verified, a mismatch (failure), BandFailed or Missing (the caller reads those back).
     */
    fun settle(batch: Batch, read: () -> ByteArray?, now: () -> Long, sleep: (Long) -> Unit, activity: () -> Unit = {}): Map<Int, SlotOutcome> {
        val expected = batch.pending.associate { it.slot to it.expected }
        val out = LinkedHashMap<Int, SlotOutcome>().apply { expected.keys.forEach { put(it, SlotOutcome.Missing(null)) } }
        val start = now(); var contact = false; var lastProgress = start
        // The first request was written during the transfer; the band has had that long to answer it already.
        val ackDeadline = maxOf(batch.firstRequestAt.takeIf { it in 0..start } ?: start, start - (Settle.ACK_MS - Settle.MIN_ACK_MS)) + Settle.ACK_MS
        while (expected.isNotEmpty()) {
            activity()
            val bytes = read()
            val token = resultToken(bytes)
            if (token != null && batch.owns(token)) {
                val v = verify(expected, bytes, token)
                if (v is Verification.Checked) {
                    var progressed = !contact
                    contact = true
                    for ((slot, o) in v.slots) if (Settle.rank(o) > Settle.rank(out.getValue(slot))) { out[slot] = o; progressed = true }
                    if (progressed) lastProgress = now()
                }
            }
            if (out.values.all { Settle.rank(it) > 0 }) break
            val t = now()
            val largest = batch.pending.filter { Settle.rank(out.getValue(it.slot)) == 0 }.maxOf { it.expected.size }
            if (if (contact) t - lastProgress >= Settle.stallMs(largest) else t >= ackDeadline) break
            sleep(Settle.POLL_MS)
        }
        return out
    }

    /** Size and SHA-256 of a whole stream (consumes it, does not close it). */
    fun measure(input: InputStream): Expected {
        val h = HashingInputStream(input)
        val buf = ByteArray(8192)
        while (h.read(buf, 0, buf.size) >= 0) { }
        return h.expected()
    }

    private fun putCrc(out: ByteArray) {
        val c = CRC32().apply { update(out, 0, out.size - 4) }.value
        ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN).putInt(out.size - 4, c.toInt())
    }

    private fun ByteArray.toHex() = joinToString("") { "%02x".format(it.toInt() and 255) }
}
