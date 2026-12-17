package dev.fit3.home

import android.content.Context
import java.util.Locale
import java.io.File
import java.io.InputStream
import java.io.DataInputStream

/** Bounded, fixed-path Music uploads. No Space probe is needed: the resident Music engine keeps /user/space.txt current in the background
 * (watch/music_app.c eng_space). The reading is used only to refuse a send that clearly does not fit; a missing or unreadable one never blocks. */
object MusicTransfer {
    /** Slot files /user/music000.f3sb .. music254.f3sb: `MP_SLOTS` in `watch/musicpage.h` (the band's track numbers are single bytes; the band's free space ends the list first). */
    const val SLOTS = 255
    /** Legacy remote listing and initial fast playback scan end after this many generic missing-file replies. */
    const val MISSING_STOP = 4
    const val SLOT_BYTES = 32 * 1024 * 1024
    const val HEADER_BYTES = 80
    const val RESERVE_BYTES = 8 * 1024 * 1024L
    const val ADDRESS_PATH = "/user/musicaddr.txt"
    const val ADDRESS_BYTES = 19 // optional r: plus six colon-separated hexadecimal bytes
    const val REFRESH_PATH = "/user/musicrefresh.bin"
    const val REFRESH_BYTES = 12
    private val addressPattern = Regex("(?i)(r:)?[0-9a-f]{2}(:[0-9a-f]{2}){5}")

    fun path(slot: Int): String {
        require(slot in 0 until SLOTS) { "Music slot must be between 0 and ${SLOTS - 1}." }
        return "/user/music${slot.toString().padStart(3, '0')}.f3sb"
    }

    /** Advisory change hint only. No verification or authorization is inferred from its presence or random token. */
    internal fun requestRefreshFiles(files: BandFiles, token: ByteArray) {
        require(token.size == REFRESH_BYTES - 4)
        val data = "MRF1".toByteArray(Charsets.US_ASCII) + token
        files.write(REFRESH_PATH, data)
        if (files.read(REFRESH_PATH, REFRESH_BYTES)?.contentEquals(data) != true)
            throw BandFiles.BandException("Music refresh hint could not be verified.")
    }

    /** The [BandLink.use] label of [requestRefresh] ([BandPrepare.QUIET]). */
    const val REFRESH_WHO = "Refresh band music"

    fun requestRefresh(context: Context): ByteArray {
        val token = ByteArray(REFRESH_BYTES - 4).also {
            val random = java.security.SecureRandom()
            do { random.nextBytes(it) } while (it.all { byte -> byte == 0.toByte() })
        }
        BandLink.use(context.applicationContext, timeoutMs = 30_000L, who = REFRESH_WHO) { files ->
            requestRefreshFiles(files, token)
        }
        return token
    }

    fun addressBytes(address: String): ByteArray {
        val a = address.trim()
        require(addressPattern.matches(a)) { "Enter the headphones' Bluetooth address as AA:BB:CC:DD:EE:FF." }
        val prefix = if (a.startsWith("r:", ignoreCase = true)) "r:" else ""
        return (prefix + a.removePrefix("r:").removePrefix("R:").uppercase(Locale.ROOT)).toByteArray(Charsets.US_ASCII)
    }

    /** Save the selected headphones independently of a song transfer. */
    fun saveAddress(context: Context, address: String) {
        val bytes = addressBytes(address)
        BandLink.use(context.applicationContext, timeoutMs = 60_000L, who = "Save earphones", viaHolder = true) { files ->
            saveAddressFiles(files, bytes, BandLink::activity)
        }
    }

    internal fun saveAddressFiles(files: BandFiles, address: String, activity: () -> Unit = {}) =
        saveAddressFiles(files, addressBytes(address), activity)

    private fun saveAddressFiles(files: BandFiles, addr: ByteArray, activity: () -> Unit) {
        val onBand = files.read(ADDRESS_PATH, ADDRESS_BYTES) { _, _ -> activity() }
        if (onBand?.contentEquals(addr) == true) return
        files.write(ADDRESS_PATH, addr) { _, _ -> activity() }
        val got = files.read(ADDRESS_PATH, ADDRESS_BYTES) { _, _ -> activity() }
        if (got?.contentEquals(addr) != true) throw BandFiles.BandException("Band read-back failed for $ADDRESS_PATH.")
    }

    /** The companion writes two track kinds and the band loads only these: v1 SBC (44.1 kHz frames, bitpool 35) and v2 Opus (48 kHz CELT packets, TOC 0xFC). */
    fun validateTrack(data: ByteArray) = validateTrack(data.inputStream(), data.size)

    private fun u16(b: ByteArray, p: Int) = (b[p].toInt() and 255) or ((b[p + 1].toInt() and 255) shl 8)
    private fun u32(b: ByteArray, p: Int) = (0..3).fold(0L) { n, i -> n or ((b[p + i].toLong() and 255) shl (8 * i)) }

    private fun validateTrack(input: InputStream, size: Int) {
        require(size in (HEADER_BYTES + 1)..SLOT_BYTES) { "Music file is empty or exceeds the band slot limit." }
        val stream = DataInputStream(input)
        val header = ByteArray(HEADER_BYTES)
        stream.readFully(header)
        require(header.copyOfRange(0, 4).contentEquals("F3SB".toByteArray(Charsets.US_ASCII)) && (header[6].toInt() and 255) == 35) { "This is not a compatible Music file." }
        when (header[4].toInt()) {
            1 -> validateSbc(header, stream, size)
            2 -> validateOpus(header, stream, size)
            else -> throw IllegalArgumentException("This is not a compatible Music file.")
        }
    }

    private fun validateSbc(header: ByteArray, stream: DataInputStream, size: Int) {
        require((header[5].toInt() and 255) == 0xBD) { "This is not a compatible Music file." }
        val frames = u32(header, 8)
        val frameLen = u16(header, 12)
        require(frameLen == 83 && frames > 0 && HEADER_BYTES + frames * frameLen == size.toLong()) { "Music file has an invalid length." }
        val frame = ByteArray(frameLen)
        repeat(frames.toInt()) {
            stream.readFully(frame)
            require((frame[0].toInt() and 255) == 0x9C && (frame[1].toInt() and 255) == 0xBD && (frame[2].toInt() and 255) == 35) { "Music file has an invalid SBC frame." }
        }
    }

    /** Header: codec byte 1, SBC stream 0xFD / bitpool 35, frames = packet count, bytes 12..13 the largest packet, 14..15 the pre-skip (watch/sbc_file.h). Payload: frames x (u16 length + packet). */
    private fun validateOpus(header: ByteArray, stream: DataInputStream, size: Int) {
        require((header[5].toInt() and 255) == MusicFormat.OPUS_B1 && header[7].toInt() == 1) { "This is not a compatible Music file." }
        val frames = u32(header, 8); val packetMax = u16(header, 12); val preSkip = u16(header, 14)
        require(frames > 0 && packetMax in 2..MusicFormat.OPUS_PKT_MAX && preSkip < MusicFormat.OPUS_FRAME) { "Music file has an invalid header." }
        require(frames <= (SLOT_BYTES - HEADER_BYTES) / 3L && HEADER_BYTES + frames * 3 <= size) { "Music file has an invalid length." }
        var remaining = size.toLong() - HEADER_BYTES; var largest = 0
        val packet = ByteArray(packetMax); val len = ByteArray(2)
        repeat(frames.toInt()) {
            require(remaining >= 2) { "Music file has an invalid length." }
            stream.readFully(len); val n = u16(len, 0); remaining -= 2
            require(n in 2..packetMax && n <= remaining) { "Music file has an invalid Opus packet length." }
            stream.readFully(packet, 0, n); remaining -= n
            require((packet[0].toInt() and 255) == MusicFormat.OPUS_TOC) { "Music file has an invalid Opus packet." }
            if (n > largest) largest = n
        }
        require(remaining == 0L) { "Music file has an invalid length." }
        require(largest == packetMax) { "Music file has an invalid header." }
    }

    /**
     * One song, one band session. Optional, for a queue that has already listed the band and checked the total space:
     * [expectEmpty] reads the destination slot first and refuses unless it is still a cleared or missing slot (a song listed minutes ago must not be overwritten
     * on the strength of that listing alone); [checkSpace] false skips the per-song space reading (the queue checked the sum of all songs); [before] runs on the
     * session after those checks and before the first write (the playlist references to the slot are removed there).
     */
    fun send(context: Context, track: File, slot: Int, address: String, expectEmpty: Boolean = false, checkSpace: Boolean = true,
             before: (BandFiles) -> Unit = {}, syncAddress: Boolean = true, progress: (Int) -> Unit = BandLink::reportProgress): String {
        return BandLink.use(context.applicationContext, timeoutMs = 60 * 60_000L, idleMs = 90_000L, who = "Music transfer") { files ->
            sendSource(files, track.length(), { track.inputStream().buffered() }, slot, address, progress, BandLink::activity, expectEmpty, checkSpace, before, syncAddress)
        }
    }

    /** The caller owns one connected session for the queue. Every successful send ends the full
     * export before returning; any failure must leave the session, not retry another write in it. */
    internal fun sendInSession(files: BandFiles, track: File, slot: Int, address: String,
                               before: (BandFiles) -> Unit, syncAddress: Boolean,
                               activity: () -> Unit = BandLink::activity, requireTombstone: Boolean = false,
                               hash: MusicHashVerify.Batch? = null, progress: (Int) -> Unit): String =
        sendSource(files, track.length(), { track.inputStream().buffered() }, slot, address,
            progress, activity, true, false, before, syncAddress, requireTombstone, hash)

    /** Byte-weighted queue progress; each song's percent includes its write and verification. */
    internal fun queuePercent(completedBytes: Long, currentBytes: Long, totalBytes: Long, percent: Int): Int =
        ((completedBytes * 100 + currentBytes * percent.coerceIn(0, 100)) / totalBytes).toInt().coerceIn(0, 100)

    /** Measured cost of the legacy write and full read-back, summed over the sends since [Timing.reset]; the baseline for any faster verification. */
    class Timing {
        private var bytes = 0L; private var writeMs = 0L; private var verifyMs = 0L; private var songs = 0
        private var hashed = 0; private var readBack = 0; private var settleMs = 0L
        private var srcMs = 0L; private var sendMs = 0L; private var ackMs = 0L; private var closeMs = 0L; private var blocks = 0
        @Synchronized fun reset() { bytes = 0; writeMs = 0; verifyMs = 0; songs = 0; hashed = 0; readBack = 0; settleMs = 0; srcMs = 0; sendMs = 0; ackMs = 0; closeMs = 0; blocks = 0 }
        /** The song-data write split between [before] and [after] snapshots of [BandFiles.writeStats]: source read, socket send, wait for the band's acknowledgement, closing steps. */
        @Synchronized fun addBlocks(before: BandFiles.WriteStats, after: BandFiles.WriteStats) {
            srcMs += (after.sourceNs - before.sourceNs) / 1_000_000; sendMs += (after.sendNs - before.sendNs) / 1_000_000
            ackMs += (after.ackNs - before.ackNs) / 1_000_000; closeMs += (after.closeNs - before.closeNs) / 1_000_000; blocks += after.blocks - before.blocks
        }
        private fun split() = if (blocks == 0) "" else " Blocks %d: source %.1f s, send %.1f s, band ack %.1f s, close %.1f s.".format(blocks, srcMs / 1000.0, sendMs / 1000.0, ackMs / 1000.0, closeMs / 1000.0)
        @Synchronized fun add(size: Long, write: Long, verify: Long) { bytes += size; writeMs += write; verifyMs += verify; songs++ }
        /** One batch's end: songs verified by the band's hash, songs read back instead, and the whole wait plus read-backs. */
        @Synchronized fun addSettle(byHash: Int, byReadBack: Int, ms: Long) { hashed += byHash; readBack += byReadBack; settleMs += ms }
        @Synchronized fun summary(): String = when {
            songs == 0 -> ""
            hashed + readBack == 0 -> "Timing: write %.1f s, read-back %.1f s for %d song(s), %.1f MB.".format(writeMs / 1000.0, verifyMs / 1000.0, songs, bytes / 1e6) + split()
            else -> "Timing: write %.1f s (with hash requests %.1f s), band check %.1f s (%d by band hash, %d read back) for %d song(s), %.1f MB.".format(
                writeMs / 1000.0, verifyMs / 1000.0, settleMs / 1000.0, hashed, readBack, songs, bytes / 1e6) + split()
        }
    }

    /** End of a hybrid batch: slots verified by the band's hash, slots read back instead, and content mismatches (failures, never read back). */
    class Settled(val byHash: List<Int>, val byReadBack: List<Int>, val mismatches: Map<Int, MusicHashVerify.SlotOutcome>,
                  /** The band published no result for this batch at all (its Music engine is probably not loaded): every song was read back. */
                  val noBandAnswer: Boolean = false) {
        val verified: List<Int> get() = byHash + byReadBack
        fun failure(): BandFiles.BandException? = if (mismatches.isEmpty()) null else BandFiles.BandException(
            "The band's check found ${mismatches.size} song(s) that differ from what was sent (slot ${mismatches.keys.joinToString { (it + 1).toString() }}): " +
                mismatches.values.first().let { o -> when (o) {
                    is MusicHashVerify.SlotOutcome.SizeMismatch -> "${o.actual} bytes stored, ${o.expected} sent"
                    is MusicHashVerify.SlotOutcome.DigestMismatch -> "SHA-256 ${o.actualHex.take(16)}… stored, ${o.expectedHex.take(16)}… sent"
                    else -> o.toString()
                } } + ". Refresh the band list and send them again.")
    }

    /**
     * Collects the band's hash results for [batch] in the same session (docs/band-data-paths.md "Batch hash request and result"). Verified: done.
     * Size or digest mismatch: a failure, never read back. Anything else (no answer, PENDING, BUSY, band FAILED, foreign or torn file): the
     * full read-back of [BandFiles.verifyStream], whose errors propagate (the session must then be left).
     */
    internal fun settleBatch(files: BandFiles, batch: MusicHashVerify.Batch, activity: () -> Unit = {},
                             now: () -> Long = System::currentTimeMillis, sleep: (Long) -> Unit = { Thread.sleep(it) },
                             progress: (done: Int, total: Int) -> Unit = { _, _ -> },
                             onNoAnswer: () -> Unit = {}): Settled {
        if (batch.isEmpty) return Settled(emptyList(), emptyList(), emptyMap())
        val t0 = System.nanoTime()
        var reads = 0; var last: ByteArray? = null; var firstAnswer: ByteArray? = null
        val outcomes = MusicHashVerify.settle(batch, { files.read(MusicHashVerify.RESULT_PATH, 4096).also { reads++; last = it; if (firstAnswer == null && MusicHashVerify.resultToken(it) != null) firstAnswer = it } }, now, sleep, activity)
        logHash("settle: ${batch.pending.size} slot(s), $reads result read(s), last result " + (last?.let { "${it.size} B, head " + it.take(16).joinToString("") { b -> "%02x".format(b) } } ?: "none") +
            ", result of this batch " + (last?.let { l -> MusicHashVerify.resultToken(l)?.let { t -> if (batch.owns(t)) "yes" else "no (another batch's)" } } ?: "none") +
            ", expected slots " + batch.pending.joinToString { it.slot.toString() } +
            ", outcomes " + batch.pending.joinToString { "${it.slot}=${outcomes.getValue(it.slot)}" } + ", ${(System.nanoTime() - t0) / 1_000_000} ms")
        val noAnswer = batch.pending.all { outcomes.getValue(it.slot) == MusicHashVerify.SlotOutcome.Missing(null) }
        if (noAnswer) logHash("band hash: no result for this batch; the band's Music engine is probably not loaded, so every song is read back")
        if (noAnswer) onNoAnswer()
        val byHash = ArrayList<Int>(); val byReadBack = ArrayList<Int>(); val mismatches = LinkedHashMap<Int, MusicHashVerify.SlotOutcome>()
        var n = 0
        for (p in batch.pending) {
            when (val o = outcomes.getValue(p.slot)) {
                MusicHashVerify.SlotOutcome.Verified -> byHash += p.slot
                is MusicHashVerify.SlotOutcome.SizeMismatch, is MusicHashVerify.SlotOutcome.DigestMismatch -> mismatches[p.slot] = o
                else -> {
                    p.source().use { input -> files.verifyStream(path(p.slot), input, p.expected.size.toInt()) { _, _ -> activity() } }
                    byReadBack += p.slot
                }
            }
            progress(++n, batch.pending.size)
        }
        if (byHash.isEmpty()) last?.let { l -> logHash("last result hex: " + l.joinToString("") { b -> "%02x".format(b) }) }
        timing.addSettle(byHash.size, byReadBack.size, (System.nanoTime() - t0) / 1_000_000)
        return Settled(byHash, byReadBack, mismatches, noAnswer)
    }
    val timing = Timing()

    internal fun logHash(msg: String) { try { android.util.Log.i("MusicHash", msg) } catch (_: Throwable) { } }

    internal fun sendFiles(files: BandFiles, track: ByteArray, slot: Int, address: String,
                           progress: (Int) -> Unit = {}, activity: () -> Unit = {}, expectEmpty: Boolean = false, checkSpace: Boolean = true,
                           before: (BandFiles) -> Unit = {}, syncAddress: Boolean = true, requireTombstone: Boolean = false,
                           hash: MusicHashVerify.Batch? = null): String {
        return sendSource(files, track.size.toLong(), { track.inputStream() }, slot, address, progress, activity, expectEmpty, checkSpace, before, syncAddress, requireTombstone, hash)
    }

    /** [hash] null: the legacy write and full read-back. Otherwise the write pass also hashes the source, the slot joins [hash] and the batch's
     *  cumulative request is written to [MusicHashVerify.REQUEST_PATH]; the caller must [settleBatch] before the song counts as verified. */
    private fun sendSource(files: BandFiles, length: Long, source: () -> InputStream, slot: Int, address: String,
                           progress: (Int) -> Unit, activity: () -> Unit, expectEmpty: Boolean, checkSpace: Boolean, before: (BandFiles) -> Unit, syncAddress: Boolean, requireTombstone: Boolean = false,
                           hash: MusicHashVerify.Batch? = null): String {
        val dest = path(slot)
        val addr = addressBytes(address)
        require(length in (HEADER_BYTES + 1L)..SLOT_BYTES.toLong()) { "Music file is empty or exceeds the band slot limit." }
        val size = length.toInt()
        source().use { validateTrack(it, size) }
        activity()
        // The background reading of the band's engine, when there is one: refuse only a send that clearly does not fit (the reading can be minutes old).
        if (checkSpace) {
            val space = runCatching { BandSpace.parse(files.read(BandSpace.PATH, BandSpace.MAX)) }.getOrNull()
            val device = when (space?.part) { 0 -> space.nand; 1 -> space.user; else -> null }
            val required = length + addr.size + RESERVE_BYTES
            // Do not credit the old slot's size: the filesystem may need room before reclaiming it.
            if (device != null && device.free < required) {
                logHash("slot ${slot + 1}: not enough space, ${device.free} B free, $required B required including reserve")
                throw BandFiles.WriteNotStarted("Not enough space: ${BandSpace.size(device.free)} free; need ${BandSpace.size(required)} including reserve.")
            }
        }
        if (expectEmpty || requireTombstone) {
            val now = MusicBand.readSlot(files, slot)
            if (requireTombstone && (now.state != MusicBand.State.EMPTY || now.fileBytes != MusicBand.TOMBSTONE.size.toLong()))
                throw MusicBand.ListingChanged("Slot ${slot + 1} no longer contains the exact cleared marker; nothing was sent. Refresh the band list.")
            if (now.state != MusicBand.State.EMPTY) throw MusicBand.ListingChanged("Slot ${slot + 1} now holds a song or other data; nothing was sent. Refresh the band list.")
        }
        before(files)
        if (syncAddress) saveAddressFiles(files, addr, activity)
        val t0 = System.nanoTime(); val ws0 = files.writeStats.copy()
        if (hash != null) {
            val expected = source().use { input ->
                val h = MusicHashVerify.HashingInputStream(input)
                files.write(dest, h, size) { done, _ -> activity(); progress((done.toLong() * 100 / size).toInt()) }
                h.expected()
            }
            check(expected.size == length) { "hashed ${expected.size} of $length bytes" }
            val t1 = System.nanoTime(); timing.addBlocks(ws0, files.writeStats.copy())
            val req = hash.add(slot, expected, System.currentTimeMillis(), source)
            files.write(MusicHashVerify.REQUEST_PATH, req) { _, _ -> activity() }
            logHash("request written for slot $slot (${expected.size} B), sent " + req.joinToString("") { "%02x".format(it) } +
                ", band holds " + (try { files.read(MusicHashVerify.REQUEST_PATH, 4096)?.joinToString("") { "%02x".format(it) } } catch (e: Exception) { "read failed: $e" }))   // not read back: a torn request fails its CRC on the band and the batch falls back to read-back
            timing.add(size.toLong(), (t1 - t0) / 1_000_000, (System.nanoTime() - t1) / 1_000_000)
            progress(100)
            return "Music written to slot ${slot + 1}; the band's check follows."
        }
        source().use { input -> files.write(dest, input, size) { done, _ -> activity(); progress((done.toLong() * 50 / size).toInt()) } }
        val t1 = System.nanoTime(); timing.addBlocks(ws0, files.writeStats.copy())
        source().use { input -> files.verifyStream(dest, input, size) { done, _ -> activity(); progress(50 + (done.toLong() * 50 / size).toInt()) } }
        timing.add(size.toLong(), (t1 - t0) / 1_000_000, (System.nanoTime() - t1) / 1_000_000)
        progress(100)
        return "Music sent to slot ${slot + 1} and verified. Open Browse on the band while disconnected to refresh."
    }
}
