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
    /** The band's scan ends after this many missing slot files in a row (`MP_MISS_STOP`). */
    const val MISSING_STOP = 4
    const val SLOT_BYTES = 32 * 1024 * 1024
    const val HEADER_BYTES = 80
    const val RESERVE_BYTES = 8 * 1024 * 1024L
    const val ADDRESS_PATH = "/user/musicaddr.txt"
    const val ADDRESS_BYTES = 19 // optional r: plus six colon-separated hexadecimal bytes
    private val addressPattern = Regex("(?i)(r:)?[0-9a-f]{2}(:[0-9a-f]{2}){5}")

    fun path(slot: Int): String {
        require(slot in 0 until SLOTS) { "Music slot must be between 0 and ${SLOTS - 1}." }
        return "/user/music${slot.toString().padStart(3, '0')}.f3sb"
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
             before: (BandFiles) -> Unit = {}, progress: (Int) -> Unit = BandLink::reportProgress): String {
        return BandLink.use(context.applicationContext, timeoutMs = 60 * 60_000L, idleMs = 90_000L, who = "Music transfer") { files ->
            sendSource(files, track.length(), { track.inputStream().buffered() }, slot, address, progress, BandLink::activity, expectEmpty, checkSpace, before)
        }
    }

    /** Byte-weighted queue progress; each song's percent includes its write and verification. */
    internal fun queuePercent(completedBytes: Long, currentBytes: Long, totalBytes: Long, percent: Int): Int =
        ((completedBytes * 100 + currentBytes * percent.coerceIn(0, 100)) / totalBytes).toInt().coerceIn(0, 100)

    internal fun sendFiles(files: BandFiles, track: ByteArray, slot: Int, address: String,
                           progress: (Int) -> Unit = {}, activity: () -> Unit = {}, expectEmpty: Boolean = false, checkSpace: Boolean = true,
                           before: (BandFiles) -> Unit = {}): String {
        return sendSource(files, track.size.toLong(), { track.inputStream() }, slot, address, progress, activity, expectEmpty, checkSpace, before)
    }

    private fun sendSource(files: BandFiles, length: Long, source: () -> InputStream, slot: Int, address: String,
                           progress: (Int) -> Unit, activity: () -> Unit, expectEmpty: Boolean, checkSpace: Boolean, before: (BandFiles) -> Unit): String {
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
            if (device != null && device.free < required) throw BandFiles.WriteNotStarted("Not enough space: ${BandSpace.size(device.free)} free; need ${BandSpace.size(required)} including reserve.")
        }
        if (expectEmpty) {
            val now = MusicBand.readSlot(files, slot)
            if (now.state != MusicBand.State.EMPTY) throw MusicBand.ListingChanged("Slot ${slot + 1} now holds a song; nothing was sent. Refresh the band list.")
        }
        before(files)
        saveAddressFiles(files, addr, activity)
        source().use { input -> files.write(dest, input, size) { done, _ -> activity(); progress((done.toLong() * 50 / size).toInt()) } }
        source().use { input -> files.verifyStream(dest, input, size) { done, _ -> activity(); progress(50 + (done.toLong() * 50 / size).toInt()) } }
        progress(100)
        return "Music sent to slot ${slot + 1} and verified. Reopen Music on the band."
    }
}
