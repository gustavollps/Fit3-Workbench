package dev.fit3.home

import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

/** Photo sizing, adaptive palette and bounded JPEG file format, mirrored by watch/photofile.h. */
object PhotoFrame {
    /** The band keeps the last [SLOTS] pictures sent, one fixed file per slot (watch/photofile.h pf_path). */
    const val SLOTS = 10
    /** The Photo app's data folder (watch/photodir.h `PHOTO_DIR`) and the WhatsApp viewer's (watch/whatsappdir.h `WHATSAPP_DIR`), each created by its band app when it first runs. */
    const val DIR = "${BandFiles.APPDATA_DIR}/photo"
    const val WHATSAPP_DIR = "${BandFiles.APPDATA_DIR}/whatsapp"
    fun path(slot: Int): String { require(slot in 0 until SLOTS); return "$DIR/photo$slot.bin" }
    const val STATUS_PATH = "$DIR/photost.bin"
    const val WHATSAPP_STATUS_PATH = "$WHATSAPP_DIR/waphotost.bin"
    /** The one file a WhatsApp picture is sent to (the band viewer copies it into its own cache); the camera ring [path] never holds one. */
    const val WHATSAPP_PHOTO_PATH = "$WHATSAPP_DIR/waphoto.bin"
    /** The ntfy viewer's picture and status files (docs/band-storage.md, storage budget); the status has the WhatsApp layout. */
    const val NTFY_PHOTO_PATH = "/user/appdata/ntfy/photo.bin"
    const val NTFY_STATUS_PATH = "/user/appdata/ntfy/status.bin"
    /** The notifications alive on the phone, written when the band asks (`NTFY LIST`; [NtfyLive]). */
    const val NTFY_LIVE_PATH = "/user/appdata/ntfy/live.bin"
    /** The fit box: twice the band screen (256 x 402) per side (watch/photofile.h PF_SRC_W, PF_SRC_H). */
    const val W = 512
    const val H = 804
    // Keep the older, larger bound for storage accounting: previously written slots cannot be deleted.
    const val MAX_BYTES = 528 + W * H
    const val JPEG_HEADER = 20
    const val PALETTE_BYTES = 512
    const val LUT_BYTES = 4096
    const val JPEG_MAX_BYTES = 196608
    const val JPEG_FILE_MAX_BYTES = JPEG_HEADER + PALETTE_BYTES + LUT_BYTES + JPEG_MAX_BYTES
    const val JPEG_DEFAULT_QUALITY = 75
    const val STATUS_SIZE = 8
    const val FLAG_ROTATED = 1

    /** Answer codes in the status file (watch/photofile.h PF_*). */
    enum class Code(val value: Int) { OK(0), PERMISSION(1), NO_PHOTO(2), DECODE(3), BUSY(4), NOT_NEW(7), SAME(8) }

    /** Whether a picture counts as taken after a "PHOTO NEW" request made at wall-clock [sinceMs]: its DATE_TAKEN (ms, 0 when unknown) or,
     *  without one, its DATE_ADDED (s, whole seconds, so compared one second loose). */
    fun isNew(takenMs: Long, addedS: Long, sinceMs: Long): Boolean = if (takenMs > 0) takenMs >= sinceMs else addedS * 1000 + 999 >= sinceMs

    /** The picture sizes: [SIZE_SMALL] is a quarter of [W] x [H] per side (128 x 201, for fast transfers), [SIZE_NORMAL] is half (the band's own 256 x 402 screen), [SIZE_LARGE] is [W] x [H]. */
    const val SIZE_SMALL = 0
    const val SIZE_NORMAL = 1
    const val SIZE_LARGE = 2
    fun boxW(size: Int) = W shr (2 - size)
    fun boxH(size: Int) = H shr (2 - size)

    data class Fit(val rotate: Boolean, val w: Int, val h: Int)

    /** How a [srcW] x [srcH] picture (already upright) goes on the screen: turned when wider than tall, then scaled to the largest size that fits. */
    fun fit(srcW: Int, srcH: Int, size: Int = SIZE_NORMAL): Fit {
        require(srcW > 0 && srcH > 0)
        val W = boxW(size); val H = boxH(size)
        val rotate = srcW > srcH
        val rw = if (rotate) srcH else srcW; val rh = if (rotate) srcW else srcH
        return if (rw.toLong() * H >= rh.toLong() * W) Fit(rotate, W, ((rh.toLong() * W + rw / 2) / rw).toInt().coerceIn(1, H))
        else Fit(rotate, ((rw.toLong() * H + rh / 2) / rh).toInt().coerceIn(1, W), H)
    }

    /** [px] (w x h, row by row) turned 90 degrees clockwise: the result is h wide and w tall, the old left column becomes the top row. */
    fun rotateCw(px: IntArray, w: Int, h: Int): IntArray {
        require(px.size == w * h)
        val out = IntArray(w * h)
        for (y in 0 until h) for (x in 0 until w) out[x * h + (h - 1 - y)] = px[y * w + x]
        return out
    }

    fun rgb565(r: Int, g: Int, b: Int): Int = ((r shr 3) shl 11) or ((g shr 2) shl 5) or (b shr 3)
    private fun r8(c: Int) = (c shr 11 and 31).let { (it shl 3) or (it shr 2) }
    private fun g8(c: Int) = (c shr 5 and 63).let { (it shl 2) or (it shr 4) }
    private fun b8(c: Int) = (c and 31).let { (it shl 3) or (it shr 2) }

    class Quantized(val palette: IntArray, val indices: ByteArray)

    /**
     * Median cut over the picture's RGB565 colours (weighted by count) into at most 256 colours, then Floyd-Steinberg dithering onto them.
     * The palette is RGB565 (what the band shows), and the error is measured against those colours. A picture with at most 256 RGB565 colours maps exactly.
     */
    fun quantize(argb: IntArray, w: Int, h: Int): Quantized {
        require(argb.size == w * h && argb.isNotEmpty())
        val count = IntArray(65536)
        for (p in argb) count[rgb565(p shr 16 and 255, p shr 8 and 255, p and 255)]++
        val keys = (0 until 65536).filter { count[it] > 0 }.toIntArray()
        val boxes = ArrayList<IntRange>().apply { add(keys.indices) }
        fun channel(k: Int, c: Int) = when (c) { 0 -> r8(k); 1 -> g8(k); else -> b8(k) }
        fun spread(box: IntRange): Pair<Int, Int> {     // (widest channel, its range)
            var best = 0; var bestRange = -1
            for (c in 0..2) { var lo = 255; var hi = 0; for (i in box) { val v = channel(keys[i], c); if (v < lo) lo = v; if (v > hi) hi = v }; if (hi - lo > bestRange) { bestRange = hi - lo; best = c } }
            return best to bestRange
        }
        while (boxes.size < 256) {
            var pick = -1; var pickRange = 0; var pickChannel = 0
            for ((i, b) in boxes.withIndex()) if (b.last > b.first) { val (c, r) = spread(b); if (r > pickRange) { pick = i; pickRange = r; pickChannel = c } }
            if (pick < 0) break
            val box = boxes[pick]
            val sorted = keys.copyOfRange(box.first, box.last + 1).sortedBy { channel(it, pickChannel) }
            for ((j, k) in sorted.withIndex()) keys[box.first + j] = k
            val total = sorted.sumOf { count[it].toLong() }
            var acc = 0L; var cut = box.first
            while (cut < box.last - 1 && acc + count[keys[cut]] <= total / 2) { acc += count[keys[cut]]; cut++ }
            boxes[pick] = box.first..cut; boxes.add(cut + 1..box.last)
        }
        val palette = IntArray(256)
        for ((i, b) in boxes.withIndex()) {
            var n = 0L; var r = 0L; var g = 0L; var bl = 0L
            for (j in b) { val k = keys[j]; val c = count[k].toLong(); n += c; r += r8(k) * c; g += g8(k) * c; bl += b8(k) * c }
            palette[i] = rgb565(((r + n / 2) / n).toInt(), ((g + n / 2) / n).toInt(), ((bl + n / 2) / n).toInt())
        }
        val used = boxes.size
        val pr = IntArray(used) { r8(palette[it]) }; val pg = IntArray(used) { g8(palette[it]) }; val pb = IntArray(used) { b8(palette[it]) }
        val nearest = IntArray(65536) { -1 }
        fun near(r: Int, g: Int, b: Int): Int {
            val k = rgb565(r, g, b)
            if (nearest[k] >= 0) return nearest[k]
            val kr = r8(k); val kg = g8(k); val kb = b8(k); var best = 0; var bestD = Int.MAX_VALUE
            for (i in 0 until used) { val dr = pr[i] - kr; val dg = pg[i] - kg; val db = pb[i] - kb; val d = 3 * dr * dr + 4 * dg * dg + 2 * db * db; if (d < bestD) { bestD = d; best = i } }
            nearest[k] = best; return best
        }
        val out = ByteArray(w * h)
        // Error rows in sixteenths: this row and the next, with one pixel of margin on both sides.
        var cur = Array(3) { IntArray(w + 2) }; var next = Array(3) { IntArray(w + 2) }
        for (y in 0 until h) {
            for (x in 0 until w) {
                val p = argb[y * w + x]
                val r = ((p shr 16 and 255) + cur[0][x + 1] / 16).coerceIn(0, 255)
                val g = ((p shr 8 and 255) + cur[1][x + 1] / 16).coerceIn(0, 255)
                val b = ((p and 255) + cur[2][x + 1] / 16).coerceIn(0, 255)
                val i = near(r, g, b); out[y * w + x] = i.toByte()
                val e = intArrayOf(r - pr[i], g - pg[i], b - pb[i])
                for (c in 0..2) { cur[c][x + 2] += e[c] * 7; next[c][x] += e[c] * 3; next[c][x + 1] += e[c] * 5; next[c][x + 2] += e[c] }
            }
            val t = cur; cur = next; next = t; for (c in 0..2) next[c].fill(0)
        }
        return Quantized(palette, out)
    }

    /** Build an RGB444 lookup to the adaptive RGB565 palette using the quantizer's weighted color distance. */
    fun paletteLut(palette: IntArray): ByteArray {
        require(palette.size == 256)
        val out = ByteArray(LUT_BYTES)
        for (key in out.indices) {
            val r = (key shr 8) * 17; val g = (key shr 4 and 15) * 17; val b = (key and 15) * 17
            var best = 0; var distance = Int.MAX_VALUE
            for (i in palette.indices) {
                val c = palette[i]; val dr = r8(c) - r; val dg = g8(c) - g; val db = b8(c) - b
                val d = 3 * dr * dr + 4 * dg * dg + 2 * db * db
                if (d < distance) { distance = d; best = i }
            }
            out[key] = best.toByte()
        }
        return out
    }

    /** Try successively smaller JPEG qualities until the file fits the band memory/storage budget. */
    fun boundedJpeg(maxQuality: Int = JPEG_DEFAULT_QUALITY, compress: (Int) -> ByteArray): ByteArray {
        var quality = maxQuality.coerceIn(0, 100)
        while (true) {
            val data = compress(quality)
            require(data.size >= 4 && data[0] == 0xff.toByte() && data[1] == 0xd8.toByte() &&
                data[data.lastIndex - 1] == 0xff.toByte() && data.last() == 0xd9.toByte()) { "Invalid JPEG" }
            if (data.size <= JPEG_MAX_BYTES) return data
            if (quality == 0) break
            quality = (quality - 10).coerceAtLeast(0)
        }
        throw IllegalArgumentException("JPEG exceeds band size limit")
    }

    /** PHJ1: 20-byte header followed by RGB565 palette, RGB444 lookup, and baseline JPEG. */
    fun encodeJpeg(seq: Int, flags: Int, w: Int, h: Int, palette: IntArray, jpeg: ByteArray): ByteArray {
        require(seq in 1..255 && flags in 0..1 && w in 1..W && h in 1..H && palette.size == 256)
        require(jpeg.size in 4..JPEG_MAX_BYTES && jpeg[0] == 0xff.toByte() && jpeg[1] == 0xd8.toByte() &&
            jpeg[jpeg.lastIndex - 1] == 0xff.toByte() && jpeg.last() == 0xd9.toByte())
        val b = ByteBuffer.allocate(JPEG_HEADER + PALETTE_BYTES + LUT_BYTES + jpeg.size).order(ByteOrder.LITTLE_ENDIAN)
        b.put("PHJ1".toByteArray(Charsets.US_ASCII)).put(seq.toByte()).put(flags.toByte())
            .putShort(w.toShort()).putShort(h.toShort()).putShort(0).putInt(jpeg.size).putInt(0)
        for (c in palette) b.putShort(c.toShort())
        b.put(paletteLut(palette)).put(jpeg)
        val out = b.array()
        val crc = CRC32().apply { update(out, JPEG_HEADER, out.size - JPEG_HEADER) }.value
        ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN).putInt(16, crc.toInt())
        return out
    }

    /** The 8-byte [STATUS_PATH] record: "PST1", sequence 1..255, code, the newest slot (0 until [SLOTS]) and how many pictures are kept (0..[SLOTS]). */
    fun status(seq: Int, code: Code, newest: Int = 0, count: Int = 0): ByteArray {
        require(seq in 1..255 && newest in 0 until SLOTS && count in 0..SLOTS)
        return ByteBuffer.allocate(STATUS_SIZE).order(ByteOrder.LITTLE_ENDIAN).put("PST1".toByteArray(Charsets.US_ASCII)).put(seq.toByte()).put(code.value.toByte()).put(newest.toByte()).put(count.toByte()).array()
    }
    /** Same status plus the requested message timestamp, without sharing the camera status file. */
    fun whatsAppStatus(seq: Int, code: Code, newest: Int, count: Int, messageTime: Long): ByteArray {
        require(messageTime > 0L)
        return ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN)
            .put(status(seq, code, newest, count)).putLong(messageTime).array()
    }
    fun nextSeq(current: Int): Int = current % 255 + 1
}
