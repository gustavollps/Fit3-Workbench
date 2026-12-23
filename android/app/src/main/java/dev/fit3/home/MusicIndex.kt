package dev.fit3.home

import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

/** The band's last complete metadata scan, not a live or authenticated inventory.
 * A stored index (any earlier scan) is only a preview. A fresh one ([awaitFresh]: the band scanned after the phone's request) replaces the
 * phone's "On the band" listing ([toSlots]) and clears the Music desync flag. Neither authorizes a write (each destination is read again right
 * before it is written) or marks a transfer verified. */
object MusicIndex {
    const val PATH = "${MusicTransfer.DIR}/idx.bin"
    const val MAX_BYTES = 24 * 1024
    const val HEADER = 16
    const val RECORD = 96
    const val BYTES = HEADER + 255 * RECORD + 4
    const val UNKNOWN_SIZE = 0xffffffffL
    enum class State { UNKNOWN, SHORT, HEADER_OK, OTHER, TOMBSTONE }
    data class Entry(val slot: Int, val state: State, val size: Long?, val track: MusicBand.Track?, val fingerprint: MusicPlaylists.Entry?)

    data class Snapshot(val entries: List<Entry>, val token: ByteArray) {
        /** Correlation only, not authentication or proof of exclusive access/current storage. */
        fun matches(request: ByteArray): Boolean = request.size == 8 && request.any { it != 0.toByte() } && token.contentEquals(request)
    }

    const val FRESH_WAIT_MS = 45_000L
    private const val FRESH_POLL_MS = 2_000L

    /** Polls [read] until the index's header echoes [token]: the band scanned after that request, so the index is as current as the band's
     * own scan, not a stored copy. Null on timeout or cancel. An unreadable or half-published file is ignored and read again. */
    fun awaitFresh(token: ByteArray, deadlineMs: Long, pause: (Long) -> Unit, cancelled: () -> Boolean = { false }, log: (String) -> Unit = {},
                   now: () -> Long = System::currentTimeMillis, read: () -> ByteArray?): Snapshot? {
        val start = now(); var reads = 0
        while (!cancelled()) {
            reads++
            val snap = runCatching { read()?.let { decodeSnapshot(it) } }.getOrNull()
            if (snap != null && snap.matches(token)) { log("index fresh: $reads read(s), ${now() - start} ms after the request"); return snap }
            if (now() - start >= deadlineMs) { log("index not fresh: $reads read(s), ${now() - start} ms, last " + (if (snap == null) "unreadable" else "older scan")); return null }
            pause(FRESH_POLL_MS)
        }
        throw java.util.concurrent.CancellationException()
    }

    /** [slots] to write, in order; [exact] are the ones the band measured as cleared markers. */
    class Plan(val slots: List<Int>, val exact: Set<Int>)

    /** The first [count] slots for a queue: the band's exact cleared markers first, then slots whose file the band could not open (never written;
     * the band does not classify a failed open as absent, so these are candidates only). SHORT and occupied slots are never used. Not a
     * reservation: each destination is read again in the session right before its write, and only a cleared marker or a missing file passes. */
    fun planFromFresh(snapshot: Snapshot, count: Int): Plan? {
        require(count in 1..MusicTransfer.SLOTS)
        val exact = snapshot.entries.filter { it.state == State.TOMBSTONE }.map { it.slot }
        val unknown = snapshot.entries.filter { it.state == State.UNKNOWN }.map { it.slot }
        val all = exact + unknown
        return if (all.size >= count) Plan(all.take(count), exact.toSet()) else null
    }

    fun decode(bytes: ByteArray): List<Entry> = decodeSnapshot(bytes).entries

    /** The "On the band" listing from an index, in the shape of a [MusicBand.list] result (slot i at index i, trailing slots the band could not
     * open dropped). A header record is a TRACK with its fingerprint; its size is 0 and its track not [MusicBand.Track.complete] when the band
     * could not measure the file. A cleared marker and a slot the band could not open are EMPTY; SHORT and OTHER are UNPLAYABLE. */
    fun toSlots(snapshot: Snapshot): List<MusicBand.Slot> {
        val out = snapshot.entries.sortedBy { it.slot }.map { e ->
            when (e.state) {
                State.HEADER_OK -> MusicBand.Slot(e.slot, MusicBand.State.TRACK, e.track, e.size ?: 0L, null, e.fingerprint)
                State.TOMBSTONE -> MusicBand.clearedSlot(e.slot)
                State.UNKNOWN -> MusicBand.Slot(e.slot, MusicBand.State.EMPTY)
                State.SHORT -> MusicBand.Slot(e.slot, MusicBand.State.UNPLAYABLE, fileBytes = e.size ?: 0L, why = "short or empty file")
                State.OTHER -> MusicBand.Slot(e.slot, MusicBand.State.UNPLAYABLE, fileBytes = e.size ?: 0L, why = "not a music file")
            }
        }.toMutableList()
        while (out.isNotEmpty() && out.last().state == MusicBand.State.EMPTY && out.last().fileBytes == 0L) out.removeAt(out.size - 1)
        return out
    }

    fun decodeSnapshot(bytes: ByteArray): Snapshot {
        require(bytes.size == BYTES && BYTES <= MAX_BYTES) { "Invalid Music index length" }
        val b = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        require(b.int == 0x494d3346) { "Invalid Music index magic" }
        val version = b.get().toInt() and 255
        require(version in 1..2 && (b.get().toInt() and 255) == RECORD && (b.short.toInt() and 65535) == MusicTransfer.SLOTS) { "Unsupported Music index" }
        val token = ByteArray(8).also { b.get(it) }
        require(version != 1 || token.all { it == 0.toByte() }) { "Invalid Music index header" }
        val crc = CRC32().apply { update(bytes, 0, BYTES - 4) }.value.toInt()
        require(crc == b.getInt(BYTES - 4)) { "Damaged Music index" }
        val entries = List(MusicTransfer.SLOTS) { slot ->
            val state = State.values().getOrNull(b.get().toInt() and 255) ?: error("Invalid Music index state")
            val fp = b.get().toInt() and 255
            require(fp in 0..1 && b.short.toInt() == 0)
            val rawSize = b.int.toLong() and 0xffffffffL
            val size = rawSize.takeUnless { it == UNKNOWN_SIZE }
            // Exact when the band's local size routine passes its guard (watch/musicindex.h MI_EXPERIMENTAL_LOCAL_SIZE), else unknown.
            require(size == null || size in 0..MusicTransfer.SLOT_BYTES.toLong())
            val hdr = ByteArray(MusicTransfer.HEADER_BYTES).also { b.get(it) }
            val a = b.int; val c = b.int
            if (state == State.HEADER_OK) {
                require((size == null || size >= MusicTransfer.HEADER_BYTES) && (fp == 1 || (a == 0 && c == 0)))
                val parsed = MusicBand.parse(slot, hdr, size ?: MusicTransfer.SLOT_BYTES.toLong())
                val t = requireNotNull(parsed.track) { "Invalid Music index track" }
                require(t.complete) { "Invalid Music index header" }
                val track = if (size == null) MusicBand.Track(t.title, t.artist, if (t.codec.isOpus) MusicCodec.OPUS_96 else t.codec, t.frames, t.durationMs, false) else t
                Entry(slot, state, size, track, if (fp == 1) MusicPlaylists.Entry(slot, a, c) else null)
            } else {
                require(fp == 0 && a == 0 && c == 0 && hdr.all { it == 0.toByte() })
                require(when (state) {
                    State.UNKNOWN -> size == null
                    State.SHORT -> size == null || size < MusicTransfer.HEADER_BYTES
                    State.TOMBSTONE -> size == MusicBand.TOMBSTONE.size.toLong()
                    State.OTHER -> size == null || size >= MusicTransfer.HEADER_BYTES
                    State.HEADER_OK -> false
                })
                Entry(slot, state, size, null, null)
            }
        }
        return Snapshot(entries, token)
    }
}
