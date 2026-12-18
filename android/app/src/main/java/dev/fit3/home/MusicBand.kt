package dev.fit3.home

/**
 * What the band holds in its Music slot files (up to [MusicTransfer.SLOTS], no fixed count), and how to clear one. Reading takes only the 80-byte header of each slot
 * ([BandFiles.readPrefix]); the layout and the duration formulas are those of `watch/sbc_file.h` (`sbf_parse_header`, `sbf_duration_ms`)
 * and the listing rule is the band's own `scan()` in `watch/music_app.c`: a slot is a track only if its first 80 bytes parse.
 * The file service cannot delete, so clearing a slot overwrites it with the 8-byte [TOMBSTONE], shorter than a header and therefore
 * never listed by the band (inferred for the file service, checked at run time by the read-back in [clear]; see docs/band-storage.md).
 * The band reads slots from 000 upward and stops after [MusicTransfer.MISSING_STOP] missing files in a row (`mp_scan_step`), so [list] does the same
 * and [firstFree] hands out the lowest cleared slot, else the next number, which never leaves a longer gap.
 */
object MusicBand {
    /** Eight ASCII bytes; fewer than [MusicTransfer.HEADER_BYTES], so the band's scan reads a short header and skips the slot. */
    val TOMBSTONE = "F3SB-GON".toByteArray(Charsets.US_ASCII)

    enum class State { TRACK, EMPTY, UNPLAYABLE }

    /** What the band holds in a slot is not what the phone's listing said (a song sent behind its back, a slot changed): the phone's Music listing is in doubt ([DesyncStore]). Nothing was overwritten. */
    class ListingChanged(message: String) : BandFiles.BandException(message)

    /** [fingerprint]: the playlist identity of a TRACK ([MusicPlaylists.fingerprint], the first 4,096 bytes), taken from the block the header read already received; null when not read (an older cached listing). */
    class Slot(val slot: Int, val state: State, val track: Track? = null, val fileBytes: Long = 0, val why: String? = null, val fingerprint: MusicPlaylists.Entry? = null) {
        /** One line for lists and the slot picker. */
        fun label(): String = when (state) {
            State.TRACK -> "Slot ${slot + 1}: ${track!!.title}"
            State.EMPTY -> "Slot ${slot + 1}: empty"
            State.UNPLAYABLE -> "Slot ${slot + 1}: not playable"
        }
    }

    class Track(val title: String, val artist: String, val codec: MusicCodec, val frames: Long, val durationMs: Long, val complete: Boolean)

    fun isTombstone(data: ByteArray) = data.contentEquals(TOMBSTONE)

    private fun u32(b: ByteArray, p: Int) = (0..3).fold(0L) { n, i -> n or ((b[p + i].toLong() and 255) shl (8 * i)) }
    private fun u16(b: ByteArray, p: Int) = (b[p].toInt() and 255) or ((b[p + 1].toInt() and 255) shl 8)
    private fun ascii(b: ByteArray, from: Int) = String(b, from, 32, Charsets.ISO_8859_1).substringBefore('\u0000')
        .filter { it.code in 0x20..0x7e }.trim()

    private val freqs = intArrayOf(16000, 32000, 44100, 48000)
    private val blocks = intArrayOf(4, 8, 12, 16)

    /** `sbc_frame_len`: the SBC frame length in bytes for byte 1 of the frame header and the bitpool; 0 when invalid. */
    fun sbcFrameLen(b1: Int, bitpool: Int): Int {
        if (bitpool < 2) return 0
        val mode = (b1 shr 2) and 3; val sub = if (b1 and 1 != 0) 8 else 4; val ch = if (mode == 0) 1 else 2
        val bits = if (mode == 1) blocks[(b1 shr 4) and 3] * 2 * bitpool else (if (mode == 3) sub else 0) + blocks[(b1 shr 4) and 3] * bitpool
        return 4 + sub * ch / 2 + (bits + 7) / 8
    }

    /** Duration in ms from the first 12 header bytes of a stored track (version byte 4, SBC byte 1 at 5, frames at 8..11); 0 when unreadable. */
    fun durationOfHeader(h: ByteArray): Long {
        if (h.size < 12) return 0
        val codec = if (h[4].toInt() == MusicFormat.VERSION_OPUS) MusicCodec.OPUS_96 else MusicCodec.SBC
        return durationMs(codec, u32(h, 8), h[5].toInt() and 255)
    }

    /** The codec text of a band row: blank while an Opus rate is only a guess (size unknown, see [stillListed]). */
    fun codecLabel(slot: Slot): String {
        val t = slot.track ?: return ""
        return if (t.codec.isOpus && slot.fileBytes <= 0L && !t.complete) "" else t.codec.label
    }

    /** `sbf_duration_ms`: v1 = frames x samples per frame / sample rate, v2 Opus = packets x 20 ms. */
    fun durationMs(codec: MusicCodec, frames: Long, b1: Int): Long {
        if (codec.isOpus) return frames * 20
        val samples = frames * blocks[(b1 shr 4) and 3] * (if (b1 and 1 != 0) 8 else 4)
        val hz = freqs[b1 shr 6].toLong()
        return samples / hz * 1000 + samples % hz * 1000 / hz
    }

    /** "3:07" or "1:02:03". */
    /** Short total length: "3h35min", "48min". */
    fun shortTotal(ms: Long): String { val m = ms / 60000; return if (m >= 60) "%dh%02dmin".format(m / 60, m % 60) else "${m}min" }

    fun clock(ms: Long): String {
        val s = ms / 1000
        return if (s >= 3600) "%d:%02d:%02d".format(s / 3600, s / 60 % 60, s % 60) else "%d:%02d".format(s / 60, s % 60)
    }

    /** Classifies one slot from its first bytes ([prefix], at most the header) and the file's [total] size; null total = no file. Mirrors `scan()`. */
    fun parse(slot: Int, prefix: ByteArray?, total: Long?): Slot {
        // The legacy transport returns null for a generic open failure, not proof of absence.
        // Keep its existing allocation convention until local filesystem error semantics are validated.
        if (prefix == null && total == null) return Slot(slot, State.EMPTY)
        if (prefix == null || total == null) return Slot(slot, State.UNPLAYABLE, fileBytes = total ?: 0L, why = "unknown file state")
        if (total == TOMBSTONE.size.toLong() && isTombstone(prefix)) return Slot(slot, State.EMPTY, fileBytes = total)
        if (total < MusicTransfer.HEADER_BYTES || prefix.size < MusicTransfer.HEADER_BYTES) return Slot(slot, State.UNPLAYABLE, fileBytes = total, why = "short or empty file")
        val h = prefix
        fun bad(why: String) = Slot(slot, State.UNPLAYABLE, fileBytes = total, why = why)
        if (!h.copyOfRange(0, 4).contentEquals("F3SB".toByteArray(Charsets.US_ASCII))) return bad("not a music file")
        val frames = u32(h, 8); val b1 = h[5].toInt() and 255; val bitpool = h[6].toInt() and 255
        val codec: MusicCodec; val complete: Boolean
        when (h[4].toInt()) {
            1 -> {
                val len = u16(h, 12)
                if (b1 != 0xBD || sbcFrameLen(b1, bitpool) == 0 || sbcFrameLen(b1, bitpool) != len) return bad("unsupported SBC header")
                if (frames > (MusicTransfer.SLOT_BYTES - MusicTransfer.HEADER_BYTES) / len) return bad("too long for a slot")
                codec = MusicCodec.SBC; complete = MusicTransfer.HEADER_BYTES + frames * len <= total
            }
            2 -> {
                val max = u16(h, 12); val skip = u16(h, 14)
                if (h[7].toInt() != 1 || b1 != MusicFormat.OPUS_B1 || sbcFrameLen(b1, bitpool) == 0) return bad("unsupported Opus header")
                if (max < 2 || max > MusicFormat.OPUS_PKT_MAX || skip >= 960 || frames == 0L) return bad("invalid Opus header")
                if (frames > (MusicTransfer.SLOT_BYTES - MusicTransfer.HEADER_BYTES) / 3) return bad("too long for a slot")
                codec = MusicCodec.opusByRate(frames, total); complete = MusicTransfer.HEADER_BYTES + frames * 3 <= total
            }
            else -> return bad("unknown file version")
        }
        return Slot(slot, State.TRACK, Track(ascii(h, 16), ascii(h, 48), codec, frames, durationMs(codec, frames, b1), complete), total)
    }

    /**
     * Reads the header of one slot: one block, as before. If that block already holds the first 4,096 bytes (or the whole file when shorter) the playlist
     * fingerprint is taken from it, at no extra transfer; a band that answers in smaller blocks gives no fingerprint (null) rather than costing more reads.
     */
    fun readSlot(files: BandFiles, slot: Int): Slot {
        val got = files.readPrefix(MusicTransfer.path(slot), MusicTransfer.HEADER_BYTES, FINGERPRINT_BYTES)
        return withFingerprint(parse(slot, got?.first, got?.second), got?.first, got?.second)
    }

    const val FINGERPRINT_BYTES = 4096

    private fun withFingerprint(s: Slot, prefix: ByteArray?, total: Long?): Slot =
        if (s.state == State.TRACK && prefix != null && total != null && prefix.size.toLong() >= minOf(FINGERPRINT_BYTES.toLong(), total))
            Slot(s.slot, s.state, s.track, s.fileBytes, s.why, MusicPlaylists.fingerprint(s.slot, prefix)) else s

    /** The slot as it is after a track whose first bytes are [prefix] (at least the header, at most the first 4,096 bytes) and whole size is [total] was written to it and read back byte for byte. */
    fun sentSlot(slot: Int, prefix: ByteArray, total: Long): Slot = withFingerprint(parse(slot, prefix, total), prefix, total)

    /** The slot after [clear] wrote and read back the marker: what [parse] returns for it. */
    fun clearedSlot(slot: Int) = Slot(slot, State.EMPTY, fileBytes = TOMBSTONE.size.toLong())

    /** [slots] (a [list] result, slot i at index i) with [slot] replaced by [sent], or appended when it is the next number. Anything else is a caller error. */
    fun withSlot(slots: List<Slot>, sent: Slot): List<Slot> {
        require(sent.slot in 0..slots.size) { "slot ${sent.slot} is beyond the listed slots" }
        return slots.toMutableList().also { if (sent.slot == it.size) it.add(sent) else it[sent.slot] = sent }
    }

    /** [slots] with [sent] put at its slot number; a gap before it is filled with slots the band could not open (EMPTY, no file), as [list] and
     * [MusicIndex.toSlots] leave them. */
    fun withSlotAt(slots: List<Slot>, sent: Slot): List<Slot> {
        require(sent.slot in 0 until MusicTransfer.SLOTS)
        val out = slots.toMutableList()
        while (out.size < sent.slot) out.add(Slot(out.size, State.EMPTY))
        return withSlot(out, sent)
    }

    /**
     * True when [now] (the slot read right before a change) is still the song the phone listed as [listed]: same title, artist, codec and length,
     * same fingerprint when both have one, and the same size and completeness when the listing knew the size (a fresh index may not: size 0, not complete).
     */
    fun stillListed(listed: Slot?, now: Slot): Boolean {
        val a = now.track; val b = listed?.track
        if (now.state != State.TRACK || a == null || b == null || listed.state != State.TRACK) return false
        if (a.title != b.title || a.artist != b.artist || a.frames != b.frames) return false
        if (listed.fingerprint != null && now.fingerprint != null && listed.fingerprint != now.fingerprint) return false
        // Without a size the Opus bitrate label is a guess (MusicIndex reports Opus 96), so only the codec family is compared then.
        val sizeKnown = listed.fileBytes != 0L || b.complete
        return if (sizeKnown) a.codec == b.codec && now.fileBytes == listed.fileBytes && a.complete == b.complete else a.codec.isOpus == b.codec.isOpus
    }

    /** A slot file that is not on the band at all (a cleared slot is a file: the 8-byte marker). */
    private fun Slot.absent() = state == State.EMPTY && fileBytes == 0L

    /**
     * The slots from 000 up to the last file the band has, with [pause] between reads as the other band listings do. Reading stops after
     * [MusicTransfer.MISSING_STOP] missing files in a row (the band's own rule) or at the last slot name; the missing ones at the end are dropped.
     * Reading a header stops after the first block, which leaves that file's export open on the band, and the band answers the next open with
     * something that is neither a size nor "AT^FI" ("unexpected file read response", seen on a band 2026-12-10). A new session starts with a clean file
     * service (the firmware flasher's size check relies on the same), so [session] is called again after every slot whose file is longer than a header;
     * missing files and short ones are read to the end and need no new session. [session] runs its block on a connected [BandFiles].
     */
    fun list(session: (work: (BandFiles) -> Unit) -> Unit, pause: (Long) -> Unit = { Thread.sleep(it) }, onSlot: (done: Int) -> Unit = {}): List<Slot> {
        val out = ArrayList<Slot>(); var missing = 0; var n = 0; var stop = false
        while (!stop && n < MusicTransfer.SLOTS) {
            session { files ->
                while (n < MusicTransfer.SLOTS) {
                    val s = readSlot(files, n).also { onSlot(n + 1) }
                    out += s; n++
                    missing = if (s.absent()) missing + 1 else 0
                    if (missing >= MusicTransfer.MISSING_STOP) { stop = true; return@session }
                    if (s.fileBytes > MusicTransfer.HEADER_BYTES) { pause(2300); return@session }      // export left open: the next slot needs a new session, 2.2 s later like the flasher's
                    if (!s.absent()) pause(250)      // a missing file's answer is already followed by a 300 ms quiet wait in BandFiles.readPrefix
                }
            }
        }
        while (out.isNotEmpty() && out.last().absent()) out.removeAt(out.size - 1)
        return out
    }

    /** [list] on one already open session (host tests with a fake band, which has no export state). */
    fun list(files: BandFiles, pause: (Long) -> Unit = { Thread.sleep(it) }, onSlot: (done: Int) -> Unit = {}): List<Slot> =
        list({ it(files) }, pause, onSlot)

    /** Where a new song goes: the lowest cleared or missing slot in [slots] (a [list] result), else the next number; null when all names are taken. */
    fun firstFree(slots: List<Slot>): Int? =
        slots.firstOrNull { it.state == State.EMPTY }?.slot ?: slots.size.takeIf { it < MusicTransfer.SLOTS }

    /**
     * Clears [slot]: reads its header, lets [check] refuse (throw) when it is not the song the caller expects, overwrites it with the [TOMBSTONE] and reads it back. Throws when the band does not return exactly those eight bytes
     * (for example if a shorter write left the old tail of the file). Returns the slot as it was.
     */
    fun clear(files: BandFiles, slot: Int, check: (Slot) -> Unit = {}): Slot {
        val before = readSlot(files, slot)
        check(before)      // the caller's last look at what is about to be overwritten; throws to stop before any write
        val path = MusicTransfer.path(slot)
        files.write(path, TOMBSTONE)
        val back = try { files.read(path, 4096) } catch (e: BandFiles.BandException) {
            throw BandFiles.BandException("Slot ${slot + 1} was overwritten but the band still reports a longer file (${e.message}); the old song may still be listed.")
        }
        if (back == null || !isTombstone(back)) throw BandFiles.BandException("Slot ${slot + 1}: read-back did not return the clear marker. Try again.")
        return before
    }

    /** Text of the result for the status line; the freed space is the band's to report, so it is not promised. */
    fun clearedMessage(before: Slot) =
        "Slot ${before.slot + 1} cleared" + (before.track?.let { " (${it.title})" } ?: "") + ": it now holds an 8-byte marker the band does not list. The free space is reported by the Storage card."
}
