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
    open class WriteNotStarted(message: String) : BandException(message)
    /** The band answered the `33bin` of a /user/hub/ file with its text "open error:-2": the folder does not exist (a freshly reset band; the hub window creates it, but non-Samsung phones never offer that window). Nothing was sent. Only [createHubFolder], called on the user's confirmation, repairs it. */
    class HubFolderMissing : WriteNotStarted("the band has no $HUB_DIR folder (a freshly reset band does not create it until the Application Hub runs once). Open the companion's Band apps tab and confirm Create folder")
    /** The band answered the `33bin` of a file in an app data folder ([APPDATA_DIR]/<app>/, watch/appdata.h) with "open error:-2": that folder does not exist yet. Nothing was sent.
     * The file service cannot create folders; the band app creates its own folder the first time it runs, so the fix is to open that app on the band once. */
    class AppDataFolderMissing(val folder: String) : WriteNotStarted("the band has no $folder folder yet: its band app creates it the first time it runs. Open the app on the band once, then try again")

    /** Cumulative `write` timing of this link session, in nanoseconds: reading the source and its CRC, handing the block to the socket, waiting for the band's `310`, and the closing `32`/`34` steps. For measurement only. */
    class WriteStats { @Volatile var sourceNs = 0L; @Volatile var sendNs = 0L; @Volatile var ackNs = 0L; @Volatile var closeNs = 0L; @Volatile var blocks = 0
        fun copy() = WriteStats().also { it.sourceNs = sourceNs; it.sendNs = sendNs; it.ackNs = ackNs; it.closeNs = closeNs; it.blocks = blocks } }
    val writeStats = WriteStats()

    /** Diagnostic sink: records transfer sizes and timing without logging paths or file contents. */
    var trace: ((String) -> Unit)? = null
    private val t0 = System.nanoTime()
    private fun ms() = (System.nanoTime() - t0) / 1_000_000
    private fun dump(b: ByteArray, len: Int = b.size): String {
        return "$len B [redacted]"
    }

    private fun send(text: String) = send(text.toByteArray(Charsets.ISO_8859_1))
    private fun send(data: ByteArray) { if (data.size <= 64) trace?.invoke("+${ms()}ms TX ${dump(data)}"); output.write(data); output.flush() }
    private fun take(n: Int): ByteArray {
        val buf = ByteArray(n); var got = 0
        while (got < n) { val r = input.read(buf, got, n - got); if (r < 0) { trace?.invoke("+${ms()}ms RX closed after $got of $n B"); throw BandException("the band closed the connection") }; got += r }
        if (n <= 64) trace?.invoke("+${ms()}ms RX ${dump(buf)}")
        return buf
    }
    /** Everything the band said instead of the expected text (the wrong reply plus its tail), as text; empty when the last [expect] matched. */
    private var lastReply = ""
    private fun expectStart(text: String, path: String = "") {
        try { expect(text) } catch (e: BandException) {
            if (text == "330" && path.startsWith("$HUB_DIR/") && lastReply.startsWith("open error:-2")) throw HubFolderMissing()
            if (text == "330" && lastReply.startsWith("open error:-2")) appDataFolder(path)?.let { throw AppDataFolderMissing(it) }
            throw WriteNotStarted(e.message ?: "the band did not accept the write")
        }
    }
    /** Throws away whatever is buffered; the discarded bytes are traced, because anything here is a reply nobody asked for. */
    private fun drain() { val n = input.available(); if (n > 0) { val b = ByteArray(minOf(n, 64)); val r = input.read(b); trace?.invoke("+${ms()}ms DRAIN dropped $n B, first ${dump(b, maxOf(r, 0))}"); if (n > r) input.skip((n - r).toLong()) } }
    /** Waits until nothing has arrived for [quietMs] (the toolkit's f3_link does the same, 0.3 s): a reply can still be on its way over RFCOMM when [available] is 0. */
    private fun drainQuiet(quietMs: Long = 300) {
        var quiet = 0L; var dropped = 0; var first: ByteArray? = null
        while (quiet < quietMs) {
            val n = input.available()
            if (n > 0) { val b = ByteArray(minOf(n, 64)); val r = input.read(b); if (first == null && r > 0) first = b.copyOf(r); dropped += n; if (n > r) input.skip((n - r).toLong()); quiet = 0 } else { pause(50); quiet += 50 }
        }
        trace?.invoke("+${ms()}ms DRAINQUIET dropped $dropped B" + (first?.let { ", first ${dump(it)}" } ?: ""))
    }
    private fun expect(text: String) {
        val got = take(text.length)
        if (!got.contentEquals(text.toByteArray(Charsets.ISO_8859_1))) {
            // Show what else follows the wrong reply (a late tail, a banner, a text error), so the log says what the band is actually saying.
            val tail = java.io.ByteArrayOutputStream(); var quiet = 0L
            while (quiet < 500 && tail.size() < 64) { val n = input.available(); if (n > 0) { val b = ByteArray(minOf(n, 64 - tail.size())); val r = input.read(b); if (r > 0) tail.write(b, 0, r); quiet = 0 } else { pause(50); quiet += 50 } }
            lastReply = String(got + tail.toByteArray(), Charsets.ISO_8859_1)
            trace?.invoke("+${ms()}ms MISMATCH expected \"$text\", got ${dump(got)}, then ${dump(tail.toByteArray())}")
            throw BandException("the band rejected the transfer: expected \"$text\", got ${got.joinToString("") { "%02x".format(it) }}")
        }
    }
    private fun be32(b: ByteArray, at: Int) = ((b[at].toLong() and 0xFF) shl 24) or ((b[at + 1].toLong() and 0xFF) shl 16) or ((b[at + 2].toLong() and 0xFF) shl 8) or (b[at + 3].toLong() and 0xFF)

    /** [read], asked a second time after [RETRY_PAUSE_MS] when it returns null: the generic open error also covers a transient failure, so one null is not proof that the file is absent. */
    fun readRetry(path: String, limit: Int = 1 shl 20, progress: (done: Int, total: Int) -> Unit = { _, _ -> }): ByteArray? =
        read(path, limit, progress) ?: run { pause(RETRY_PAUSE_MS); read(path, limit, progress) }

    /** The file's bytes, or null on the band's generic file-open error (including a missing file). Always ends a successful export. */
    fun read(path: String, limit: Int = 1 shl 20, progress: (done: Int, total: Int) -> Unit = { _, _ -> }): ByteArray? {
        require((readable(path) || probeReadable(path)) && ".." !in path && path.none { it == '\u0000' || it.code > 0x7e }) { "path" }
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

    /**
     * Tells the band the caller's name: one ordinary `061` read of [path] ([CallName.path]), which the band answers as for a missing file.
     * That answer means the file service got it, not that anything is shown. No retry, no file written. The path is the name, so nothing of
     * this exchange is traced beyond a redacted line, and no exception text carries it.
     */
    fun sendCallName(path: String) {
        require((path.startsWith(CallName.PREFIX) || path.startsWith(CallName.PHONE_PREFIX)) && path.drop(CallName.PREFIX.length).all { it in 'A'..'Z' || it in 'a'..'z' || it in '0'..'9' || it == '-' || it == '_' }) { "path" }
        val sink = trace
        trace = null
        try {
            drain(); sink?.invoke("+${ms()}ms TX 061${CallName.redacted(path)}")
            send("061$path\u0000")
            val head = take(5)
            drainQuiet()                                  // the rest of the reply, before the next command of this session
            if (!head.contentEquals("AT^FI".toByteArray(Charsets.ISO_8859_1))) throw BandException("unexpected reply to the caller name")
            sink?.invoke("+${ms()}ms RX answered 061${CallName.redacted(path)}")
        } finally { trace = sink }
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

    /**
     * Creates /user/hub with the one factory command this app ever sends, `01FI^MKDIR=/user/hub` (idempotent on the band: it opens the folder, else makes it).
     * The command is a constant with no argument; call it only after the user confirmed it, never from a background path. The band's reply goes to its own log, so the
     * proof is the next write into the folder, not an answer here.
     */
    fun createHubFolder() {
        drainQuiet(); send(MKDIR_HUB); pause(500); drainQuiet()
    }

    /** Writes [data] to [path] (only under /user/, ASCII). The band answers every step; any other answer aborts. */
    fun write(path: String, data: ByteArray, progress: (sent: Int, total: Int) -> Unit = { _, _ -> }) {
        write(path, data.inputStream(), data.size, progress)
    }

    fun write(path: String, source: InputStream, size: Int, progress: (sent: Int, total: Int) -> Unit = { _, _ -> }) {
        require(path.startsWith("/user/") && path.none { it == ',' || it.code !in 0x21..0x7e }) { "path" }
        require(size > 0) { "empty file" }
        drainQuiet(); send("300"); expectStart("300")
        send("33bin,$path,$size"); expectStart("330", path)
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
        const val RETRY_PAUSE_MS = 500L
        const val BLOCK = 39600
        const val HUB_DIR = "/user/hub"
        /** Our band apps' own data folders, one per app ([APPDATA_DIR]/<app>), created by the band app itself: watch/appdata.h, docs/band-storage.md "App data folders". */
        const val APPDATA_DIR = "/user/appdata"
        /** The app data folder that holds [path] (`/user/appdata/music` for `/user/appdata/music/t000.f3sb`), or null when [path] is not a file inside one. */
        fun appDataFolder(path: String): String? {
            if (!path.startsWith("$APPDATA_DIR/")) return null
            val app = path.substring(APPDATA_DIR.length + 1).substringBefore('/', "")
            return if (app.isEmpty()) null else "$APPDATA_DIR/$app"
        }
        /** The only factory (`FI^`) command the companion sends; fixed text, see [createHubFolder] and docs/band-storage.md. */
        const val MKDIR_HUB = "01FI^MKDIR=/user/hub\u0000"
        /** The one firmware file the band takes; it is overwritten by every flash, never a second package (docs/band-storage.md). */
        const val OTA_PATH = "/user/ota/R390_WEB_FOTA.bin"
        const val OTA_COMMAND = "00AT^OTA_UPDATE"
        /** Files outside /user/ that may be read (never written): the band's notice history, for the seq_id probe. */
        val READ_ONLY = setOf("/nand/user/notice_history_data.txt")
        /** Read-only folders outside /user/: the band's own user data, system images and fonts (never written). */
        val READ_PREFIXES = listOf("/nand/user/", "/nand/system/image/", "/nand/system/font/", "/nand/system/wf/")
        /** Read-any probe: any absolute path, for [read] only (never a write), and only in a build made with the ignored file `.cache/probe-read-any` = `on` (`BuildConfig.PROBE_READ_ANY`, false in every committed state; docs/install.md#read-any-probe-default-off). */
        fun probeReadable(path: String, enabled: Boolean = BuildConfig.PROBE_READ_ANY) = enabled && path.startsWith("/")
        fun readable(path: String) = path.startsWith("/user/") || path in READ_ONLY || READ_PREFIXES.any { path.startsWith(it) }
    }
}

/** A file the band holds that is present but cannot be decoded (wrong size, magic, checksum or contents). */
class DamagedBandFile(message: String, cause: Throwable? = null) : Exception(message, cause)
