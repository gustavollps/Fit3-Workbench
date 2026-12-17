package dev.fit3.home

import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.util.zip.CRC32

/**
 * The band's file service (RFCOMM, the Application Hub patches): read `061<path>` / `062`, write `300`, `33bin,<path>,<len>`, blocks + CRC-32, `32`, `34`.
 * Written from the protocol as documented in docs/protocol.md and exercised by the PC tools; no code taken from the GPL companion.
 * One client at a time on the band: Galaxy Wearable must not hold the channel. Blocking; run off the main thread. The caller bounds the time by closing the stream.
 */
class BandFiles(private val input: InputStream, private val output: OutputStream, private val pause: (Long) -> Unit = { Thread.sleep(it) }) {
    open class BandException(message: String) : IOException(message)
    /** The band did not accept the write command (the "300" or "33bin" step): no data was sent and nothing on the band changed. */
    class WriteNotStarted(message: String) : BandException(message)

    /** Cumulative `write` timing of this link session, in nanoseconds: reading the source and its CRC, handing the block to the socket, waiting for the band's `310`, and the closing `32`/`34` steps. For measurement only. */
    class WriteStats { @Volatile var sourceNs = 0L; @Volatile var sendNs = 0L; @Volatile var ackNs = 0L; @Volatile var closeNs = 0L; @Volatile var blocks = 0
        fun copy() = WriteStats().also { it.sourceNs = sourceNs; it.sendNs = sendNs; it.ackNs = ackNs; it.closeNs = closeNs; it.blocks = blocks } }
    val writeStats = WriteStats()

    private fun send(text: String) = send(text.toByteArray(Charsets.ISO_8859_1))
    private fun send(data: ByteArray) { output.write(data); output.flush() }
    private fun take(n: Int): ByteArray {
        val buf = ByteArray(n); var got = 0
        while (got < n) { val r = input.read(buf, got, n - got); if (r < 0) throw BandException("the band closed the connection"); got += r }
        return buf
    }
    private fun expectStart(text: String) { try { expect(text) } catch (e: BandException) { throw WriteNotStarted(e.message ?: "the band did not accept the write") } }
    private fun drain() { while (input.available() > 0) input.skip(input.available().toLong()) }
    /** Waits until nothing has arrived for [quietMs] (the toolkit's f3_link does the same, 0.3 s): a reply can still be on its way over RFCOMM when [available] is 0. */
    private fun drainQuiet(quietMs: Long = 300) {
        var quiet = 0L
        while (quiet < quietMs) {
            val n = input.available()
            if (n > 0) { input.skip(n.toLong()); quiet = 0 } else { pause(50); quiet += 50 }
        }
    }
    private fun expect(text: String) {
        val got = take(text.length)
        if (!got.contentEquals(text.toByteArray(Charsets.ISO_8859_1))) throw BandException("the band rejected the transfer: expected \"$text\", got ${got.joinToString("") { "%02x".format(it) }}")
    }
    private fun be32(b: ByteArray, at: Int) = ((b[at].toLong() and 0xFF) shl 24) or ((b[at + 1].toLong() and 0xFF) shl 16) or ((b[at + 2].toLong() and 0xFF) shl 8) or (b[at + 3].toLong() and 0xFF)

    /** The file's bytes, or null on the band's generic file-open error (including a missing file). Always ends a successful export. */
    fun read(path: String, limit: Int = 1 shl 20, progress: (done: Int, total: Int) -> Unit = { _, _ -> }): ByteArray? {
        require(readable(path) && ".." !in path && path.none { it == '\u0000' || it.code > 0x7e }) { "path" }
        drain(); send("061$path\u0000")
        val head = take(5)
        if (head[0].toInt() != 0x40) {
            // Observed missing-file replies start AT^FI; discard their late tail before the
            // next command. Other replies are protocol failures, not evidence of absence.
            // AT^FI is a generic file error, so it does not prove why the open failed.
            drainQuiet()
            if (head.contentEquals("AT^FI".toByteArray(Charsets.ISO_8859_1))) return null
            throw BandException("unexpected file read response (${head.joinToString("") { "%02x".format(it) }})")
        }
        val total = be32(head, 1)
        if (total > limit) throw BandException("$path is $total bytes, over the limit of $limit")
        val out = java.io.ByteArrayOutputStream()
        while (out.size() < total) {
            send("062"); val h = take(5); val n = be32(h, 1)
            if (h[0].toInt() != 0x40 || n == 0L || n > total - out.size()) throw BandException("invalid block while reading")
            val block = take(n.toInt()); val sum = be32(take(4), 0)
            if (block.fold(0L) { a, b -> a + (b.toLong() and 0xFF) } and 0xFFFFFFFFL != sum) throw BandException("checksum error while reading")
            out.write(block); progress(out.size(), total.toInt())
        }
        send("062"); pause(100)
        return out.toByteArray()
    }

    /** The first [want] bytes of a file (fewer when the file is shorter) and the file's total size, or null when the band cannot open it.
     * Unlike [read] it stops asking for blocks as soon as [want] bytes are in hand, so a header costs one block, not the whole file. The last
     * "062" that ends an export is NOT sent for a file left unfinished: that early stop is inferred to be harmless (the firmware flasher's size check
     * also leaves an export after the length answer) but is not measured, see docs/band-storage.md.
     * [keep] (at least [want]): the bytes that arrived in the blocks asked for are returned up to this many instead of being cut to [want]; no block is asked
     * for beyond [want], so the caller gets the rest of the first block for nothing, and may get fewer than [keep] bytes (a short block). */
    fun readPrefix(path: String, want: Int, keep: Int = want): Pair<ByteArray, Long>? {
        require(readable(path) && ".." !in path && path.none { it == '\u0000' || it.code > 0x7e } && want > 0) { "path" }
        // A header read leaves the file's export open; its late bytes can still arrive after the next open (seen 2026-12-10: random-looking five bytes
        // as the answer). Reads change nothing on the band, so an unrecognised answer is flushed and the open is asked once more.
        var head: ByteArray
        var attempt = 0
        while (true) {
            drain(); send("061$path\u0000")
            head = take(5)
            if (head[0].toInt() == 0x40 || head.contentEquals("AT^FI".toByteArray(Charsets.ISO_8859_1))) break
            drainQuiet(800)
            if (++attempt >= 3) throw BandException("unexpected file read response (${head.joinToString("") { "%02x".format(it) }})")
        }
        if (head[0].toInt() != 0x40) { drainQuiet(); return null }
        val total = be32(head, 1)
        val out = java.io.ByteArrayOutputStream()
        val goal = minOf(want.toLong(), total)
        while (out.size() < goal) {
            send("062"); val h = take(5); val n = be32(h, 1)
            if (h[0].toInt() != 0x40 || n == 0L || n > total - out.size() || n > (1 shl 20)) throw BandException("invalid block while reading")
            val block = take(n.toInt()); val sum = be32(take(4), 0)
            if (block.fold(0L) { a, b -> a + (b.toLong() and 0xFF) } and 0xFFFFFFFFL != sum) throw BandException("checksum error while reading")
            out.write(block)
        }
        if (out.size().toLong() >= total) { send("062"); pause(100) }     // whole file taken: end the export the usual way
        return out.toByteArray().let { if (it.size > maxOf(keep, want)) it.copyOf(maxOf(keep, want)) else it } to total
    }

    /** Writes [data] to [path] (only under /user/, ASCII). The band answers every step; any other answer aborts. */
    fun write(path: String, data: ByteArray, progress: (sent: Int, total: Int) -> Unit = { _, _ -> }) {
        write(path, data.inputStream(), data.size, progress)
    }

    fun write(path: String, source: InputStream, size: Int, progress: (sent: Int, total: Int) -> Unit = { _, _ -> }) {
        require(path.startsWith("/user/") && path.none { it == ',' || it.code !in 0x21..0x7e }) { "path" }
        require(size > 0) { "empty file" }
        drainQuiet(); send("300"); expectStart("300")
        send("33bin,$path,$size"); expectStart("330")
        var at = 0
        val stream = java.io.DataInputStream(source)
        while (at < size) {
            val n = minOf(BLOCK, size - at)
            val b0 = System.nanoTime()
            val block = ByteArray(n)
            stream.readFully(block)
            val crc = CRC32().apply { update(block) }.value
            progress(at, size)
            val b1 = System.nanoTime()
            send(block + byteArrayOf(crc.toByte(), (crc shr 8).toByte(), (crc shr 16).toByte(), (crc shr 24).toByte()))
            val b2 = System.nanoTime()
            expect("310"); at += n; progress(at, size)
            val b3 = System.nanoTime()
            writeStats.sourceNs += b1 - b0; writeStats.sendNs += b2 - b1; writeStats.ackNs += b3 - b2; writeStats.blocks++
        }
        val c0 = System.nanoTime()
        send("32"); expect("320"); pause(250); send("34"); expect("340")
        writeStats.closeNs += System.nanoTime() - c0
    }

    /**
     * Firmware only (f3_flash.py check_size + read_back): asks the band for [path]'s length, requires it to equal [expected].size, then reads the whole file
     * block by block, comparing every block with [expected] and with the band's own checksum of it (sum of bytes, big endian), pausing [blockPauseMs] between
     * blocks as the PC does. Any difference throws, so the caller never starts an install on a file that is not identical.
     */
    fun verifyIdentical(path: String, expected: ByteArray, blockPauseMs: Long = 250, progress: (done: Int, total: Int) -> Unit = { _, _ -> }) {
        require(path == OTA_PATH) { "path" }
        verifyStream(path, expected.inputStream(), expected.size, blockPauseMs, progress)
    }

    fun verifyStream(path: String, source: InputStream, size: Int, blockPauseMs: Long = 0, progress: (done: Int, total: Int) -> Unit = { _, _ -> }) {
        require(readable(path) && ".." !in path && path.none { it == '\u0000' || it.code > 0x7e }) { "path" }
        val stream = java.io.DataInputStream(source)
        drainQuiet(); send("061$path\u0000")
        val head = take(5)
        if (head[0].toInt() != 0x40) { drainQuiet(); throw BandException("could not check the file on the band: it does not answer for $path") }
        val total = be32(head, 1)
        if (total != size.toLong()) throw BandException("the file on the band is $total bytes, the package ${size}: NOT installing")
        pause(blockPauseMs)
        var off = 0
        while (off < total) {
            send("062"); val h = take(5); val n = be32(h, 1)
            if (h[0].toInt() != 0x40 || n <= 0 || n > (1 shl 20) || n > total - off) throw BandException("invalid block while reading the file back: NOT installing")
            val block = take(n.toInt()); val sum = be32(take(4), 0)
            if (block.fold(0L) { a, b -> a + (b.toLong() and 0xFF) } and 0xFFFFFFFFL != sum) throw BandException("checksum error while reading the file back (Bluetooth): try again")
            val expectedBlock = ByteArray(block.size)
            stream.readFully(expectedBlock)
            for (i in block.indices) if (block[i] != expectedBlock[i]) throw BandException("the content on the band differs from the package at byte ${off + i}: NOT installing")
            off += block.size; progress(off, total.toInt())
            pause(blockPauseMs)
        }
        send("062"); pause(100)      // the last "062" ends the export
    }

    /**
     * Firmware only: sends the OTA command that makes the band restart and install the package waiting at [OTA_PATH] (f3_flash.py start_update). It cannot be cancelled.
     * Returns the band's 4-byte answer, or null when it did not answer within [waitMs] (it may restart first; both are normal).
     */
    fun startOtaUpdate(waitMs: Long = 6_000): ByteArray? {
        drainQuiet(); send(OTA_COMMAND)
        // The band may restart and drop the link before it answers (f3_flash.py start_update treats a read error as "no answer"): once sent, nothing here is a failure.
        return try {
            var waited = 0L
            while (input.available() < 4 && waited < waitMs) { pause(100); waited += 100 }
            if (input.available() >= 4) take(4) else null
        } catch (_: IOException) { null }
    }

    companion object {
        const val BLOCK = 39600
        /** The one firmware file the band takes; it is overwritten by every flash, never a second package (docs/band-storage.md). */
        const val OTA_PATH = "/user/ota/R390_WEB_FOTA.bin"
        const val OTA_COMMAND = "00AT^OTA_UPDATE"
        /** Files outside /user/ that may be read (never written): the band's notice history, for the seq_id probe. */
        val READ_ONLY = setOf("/nand/user/notice_history_data.txt")
        /** Read-only folders outside /user/: the band's own user data, system images and fonts (never written). */
        val READ_PREFIXES = listOf("/nand/user/", "/nand/system/image/", "/nand/system/font/")
        fun readable(path: String) = path.startsWith("/user/") || path in READ_ONLY || READ_PREFIXES.any { path.startsWith(it) }
    }
}
