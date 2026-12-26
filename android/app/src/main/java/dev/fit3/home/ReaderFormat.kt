// SPDX-License-Identifier: Apache-2.0
// Derived from fit3-reader (z4hida1i, Apache-2.0): phone/src/fit3/reader/Format.java, ported to Kotlin and changed to the per-document meta files of watch/readermeta.h.
package dev.fit3.home

import java.io.ByteArrayOutputStream
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.charset.StandardCharsets
import java.util.zip.CRC32

/**
 * The files the Reader band app reads from /user/appdata/reader (formats: watch/readermeta.h, docs/reader-app.md) and which documents stay on the band.
 * Pure JVM, so the unit tests run on a PC. The band keeps no index file: the library is the 20 meta files `mNN.bin` plus the band-owned `state.bin`.
 */
object ReaderFormat {
    const val DOCS = 20                       // watch/readermeta.h RD_DOCS
    const val CHUNKS = 250                    // RD_CHUNKS
    const val PPC_MAX = 16                    // RD_PPC_MAX
    const val TITLE = 44
    const val PACK_MAX = 220_000              // RD_PACK_MAX
    const val PIX_MAX = 496_000               // RD_PAGE_PIX
    const val BUSY = 2                        // Doc.flags: the phone is writing this slot (DOC_BUSY)
    const val DELETED = 1; const val CLEANED = 2     // DocState.flags the band sets
    const val NO_ROOM = -1; const val CLEAN_FIRST = -2
    /** The most the live documents plus what removed ones still hold may add up to on the band: about 110 MB are free on a band; the rest is headroom. */
    const val DISK_MAX = 95_000_000L
    const val DIR = "/user/appdata/reader"
    const val STATE = "$DIR/state.bin"
    const val META_SIZE = 72; const val STATE_SIZE = 256
    const val MAGIC_META = 0x314d4452        // "RDM1"
    const val MAGIC_STATE = 0x31534452       // "RDS1"
    const val MAGIC_CHUNK = 0x31434452       // "RDC1"
    /** Files over this are refused before reading them into memory. */
    const val FILE_MAX = 60 shl 20

    fun metaPath(slot: Int) = String.format(java.util.Locale.ROOT, "%s/m%02d.bin", DIR, slot)
    fun chunkPath(slot: Int, chunk: Int) = String.format(java.util.Locale.ROOT, "%s/s%02d%03d.bin", DIR, slot, chunk)
    fun crc(b: ByteArray, from: Int, to: Int): Int { val c = CRC32(); c.update(b, from, to - from); return c.value.toInt() }
    private fun le(n: Int): ByteBuffer = ByteBuffer.allocate(n).order(ByteOrder.LITTLE_ENDIAN)

    class Doc {
        var gen = 0; var bytes = 0; var added = 0; var pages = 0; var ppc = 0; var hw = 0; var chunks = 0; var kind = 0; var flags = 0; var title = ""
        fun copy() = Doc().also { it.gen = gen; it.bytes = bytes; it.added = added; it.pages = pages; it.ppc = ppc; it.hw = hw; it.chunks = chunks; it.kind = kind; it.flags = flags; it.title = title }
    }

    /** The meta file of one slot: "RDM1", crc32 of the bytes from offset 8, then the 64-byte Doc. */
    fun encodeMeta(d: Doc): ByteArray {
        val b = le(META_SIZE); b.putInt(MAGIC_META).putInt(0)
        b.putInt(d.gen).putInt(d.bytes).putInt(d.added).putShort(d.pages.toShort()).put(d.ppc.toByte()).put(d.hw.toByte()).put(d.chunks.toByte()).put(d.kind.toByte()).put(d.flags.toByte()).put(0)
        val t = d.title.toByteArray(StandardCharsets.US_ASCII); b.put(t.copyOf(minOf(t.size, TITLE - 1)).copyOf(TITLE))
        b.putInt(4, crc(b.array(), 8, META_SIZE)); return b.array()
    }

    /** null when the bytes are not a whole, intact meta that the band would accept (watch/readermeta.h `rd_meta_ok`). */
    fun decodeMeta(a: ByteArray?): Doc? {
        if (a == null || a.size != META_SIZE) return null
        val b = ByteBuffer.wrap(a).order(ByteOrder.LITTLE_ENDIAN)
        if (b.int != MAGIC_META || b.int != crc(a, 8, META_SIZE)) return null
        val d = Doc(); d.gen = b.int; d.bytes = b.int; d.added = b.int; d.pages = b.short.toInt() and 0xffff
        d.ppc = b.get().toInt() and 255; d.hw = b.get().toInt() and 255; d.chunks = b.get().toInt() and 255; d.kind = b.get().toInt() and 255; d.flags = b.get().toInt() and 255; b.get()
        val t = ByteArray(TITLE); b.get(t); var n = 0; while (n < TITLE && t[n].toInt() != 0) n++
        if (n == TITLE) return null
        d.title = String(t, 0, n, StandardCharsets.US_ASCII)
        if (d.chunks > CHUNKS) return null
        if (d.pages > 0 && (d.ppc == 0 || d.ppc > PPC_MAX || d.pages > d.ppc * d.chunks)) return null
        return d
    }

    /** The band's own record of what it did with each slot (reader_app.c StateFile): opened time, page, deleted and cleaned marks. */
    class State {
        var clock = 0; val gen = IntArray(DOCS); val opened = IntArray(DOCS); val page = IntArray(DOCS); val flags = IntArray(DOCS)
    }

    fun decodeState(a: ByteArray?): State? {
        if (a == null || a.size != STATE_SIZE) return null
        val b = ByteBuffer.wrap(a).order(ByteOrder.LITTLE_ENDIAN)
        if (b.int != MAGIC_STATE || b.int != crc(a, 8, STATE_SIZE)) return null
        val s = State(); s.clock = b.int; b.int
        for (i in 0 until DOCS) { s.gen[i] = b.int; s.opened[i] = b.int; s.page[i] = b.short.toInt() and 0xffff; s.flags[i] = b.get().toInt() and 255; b.get() }
        return s
    }

    /** Test and tool helper: the bytes of a state file as the band writes them. */
    fun encodeState(s: State): ByteArray {
        val b = le(STATE_SIZE); b.putInt(MAGIC_STATE).putInt(0).putInt(s.clock).putInt(0)
        for (i in 0 until DOCS) b.putInt(s.gen[i]).putInt(s.opened[i]).putShort(s.page[i].toShort()).put(s.flags[i].toByte()).put(0)
        b.putInt(4, crc(b.array(), 8, STATE_SIZE)); return b.array()
    }

    /** What is on the band: the 20 meta files seen through the band's own state. Mutations are listed in [dirty] (slots whose meta must be written, in order). */
    class Library(val docs: Array<Doc> = Array(DOCS) { Doc() }, st: State? = null, var clock: Int = 0) {
        val st: State = st ?: State()
        val dirty = LinkedHashSet<Int>()

        fun copy() = Library(Array(DOCS) { docs[it].copy() }, st, clock)
        fun live(i: Int) = docs[i].pages > 0 && !(st.gen[i] == docs[i].gen && (st.flags[i] and DELETED) != 0)
        fun rank(i: Int) = maxOf(docs[i].added, if (st.gen[i] == docs[i].gen) st.opened[i] else 0)
        fun opened(i: Int) = st.gen[i] == docs[i].gen && st.opened[i] != 0
        fun page(i: Int) = if (st.gen[i] == docs[i].gen) st.page[i] else 0
        fun used(): Long { var n = 0L; for (i in 0 until DOCS) if (live(i)) n += docs[i].bytes.toLong() and 0xffffffffL; return n }
        fun liveCount() = (0 until DOCS).count { live(it) }
        private fun newGen(): Int { var g = (System.currentTimeMillis() / 1000).toInt(); for (d in docs) if (d.gen >= g) g = d.gen + 1; return g }

        /** The band has emptied every file of this slot and says so. */
        private fun cleaned(i: Int) = !live(i) && st.gen[i] == docs[i].gen && (st.flags[i] and CLEANED) != 0
        /** Bytes a slot without a document may still take on the band: a removed or half-sent document keeps its size in its meta until the band has cleaned it. */
        fun leftover(i: Int): Long = if (live(i) || cleaned(i)) 0 else docs[i].bytes.toLong() and 0xffffffffL

        fun remove(i: Int) {
            val d = docs[i]; val n = Doc(); val c = cleaned(i); n.gen = newGen(); n.hw = if (c) 0 else maxOf(d.hw, d.chunks); n.bytes = if (c) 0 else d.bytes
            docs[i] = n; dirty.add(i)
        }

        /** Gives up documents whose transfer never finished, so the band cleans them. True when there were any. */
        fun release(): Boolean {
            var any = false
            for (i in 0 until DOCS) if ((docs[i].flags and BUSY) != 0) { any = true; val d = docs[i]; if (d.bytes == 0) { d.hw = CHUNKS; d.bytes = 20_000_000 }; remove(i) }
            return any
        }
        /** Nothing is known about what the band holds: have it look through every slot. */
        fun suspectAll() { for (i in 0 until DOCS) { remove(i); docs[i].hw = CHUNKS } }

        /** Live slots to free, oldest first, so a document of [need] bytes fits under [quota] and the count; null when it cannot. */
        fun evict(need: Long, quota: Long): List<Int>? {
            val out = ArrayList<Int>(); var used = used()
            val live = (0 until DOCS).filter { live(it) }.sortedWith { a, b -> Integer.compareUnsigned(rank(a), rank(b)) }
            var count = live.size
            for (i in live) {
                if (used + need <= quota && count < DOCS) break
                out.add(i); used -= docs[i].bytes.toLong() and 0xffffffffL; count--
            }
            return if (used + need <= quota && count < DOCS) out else null
        }

        /** Makes room and reserves a slot: the meta to write before the chunks. Returns the slot, [NO_ROOM], or [CLEAN_FIRST] when the band has to empty removed documents before this one fits. */
        fun begin(need: Long, chunks: Int, quota: Long): Int {
            release(); val out = evict(need, quota) ?: return NO_ROOM
            for (i in out) remove(i)
            var slot = -1
            for (i in 0 until DOCS) if (!live(i) && (slot < 0 || leftover(i) > leftover(slot) || (leftover(i) == leftover(slot) && docs[i].hw < docs[slot].hw))) slot = i     // writing over the largest leftover needs the least new space
            if (slot < 0) return NO_ROOM
            var disk = used() + maxOf(need, leftover(slot)); for (i in 0 until DOCS) if (i != slot) disk += leftover(i)
            tick(); if (disk > DISK_MAX) return CLEAN_FIRST
            remove(slot); val d = docs[slot]; d.flags = BUSY; d.hw = maxOf(d.hw, chunks); d.bytes = maxOf(d.bytes.toLong() and 0xffffffffL, need).toInt(); return slot
        }
        private fun tick() { clock = maxOf(clock, st.clock) + 1 }

        /** The document is complete on the band: the meta to write last. */
        fun commit(slot: Int, p: Packed) {
            val d = docs[slot]; d.flags = 0; d.title = p.title; d.pages = p.pages; d.ppc = p.ppc; d.chunks = p.chunkCount(); d.hw = maxOf(d.hw, d.chunks); d.kind = p.kind; d.bytes = p.bytes.toInt(); d.added = clock; dirty.add(slot)
        }
    }

    /** A document: pages packed into chunks of [ppc] pages. */
    class Packed(val title: String, val kind: Int, val ppc: Int) {
        var pages = 0; private set
        var bytes = 0L; private set
        private val page = ArrayList<ByteArray>()
        fun add(record: ByteArray) { page.add(record); pages++; bytes += record.size + 8 }
        fun full() = pages >= ppc * CHUNKS
        fun chunkCount() = (pages + ppc - 1) / ppc
        /** "RDC1", gen, u16 first page, u16 page count n, n+1 offsets, then the page records (watch/readermeta.h, docs/reader-app.md). */
        fun chunk(c: Int, gen: Int): ByteArray {
            val first = c * ppc; val n = minOf(ppc, pages - first); var at = 12 + 4 * (n + 1); var size = at
            for (i in 0 until n) size += page[first + i].size
            val b = le(size); b.putInt(MAGIC_CHUNK).putInt(gen).putShort(first.toShort()).putShort(n.toShort()).putInt(at)
            for (i in 0 until n) { at += page[first + i].size; b.putInt(at) }
            for (i in 0 until n) b.put(page[first + i])
            return b.array()
        }
    }

    /** u16 type, u16 w, u16 h, u16 0, u32 length, u32 crc32(payload), payload. */
    fun record(type: Int, w: Int, h: Int, payload: ByteArray): ByteArray {
        val b = le(16 + payload.size); b.putShort(type.toShort()).putShort(w.toShort()).putShort(h.toShort()).putShort(0).putInt(payload.size).putInt(crc(payload, 0, payload.size)).put(payload); return b.array()
    }

    /** A page of writing from ARGB pixels: 16 levels of ink. null when it packs too large for the band (use a smaller picture). */
    fun inkPage(argb: IntArray, w: Int, h: Int): ByteArray? {
        val stride = (w + 1) / 2; val px = ByteArray(stride * h); if (px.size > PIX_MAX) return null
        for (y in 0 until h) for (x in 0 until w) {
            val v = ((255 - lum(argb[y * w + x])) * 15 + 127) / 255
            px[y * stride + x / 2] = (px[y * stride + x / 2].toInt() or (if ((x and 1) == 0) v shl 4 else v)).toByte()
        }
        val z = lz4(px); return if (z.size > PACK_MAX) null else record(1, w, h, z)
    }

    /** The same with 4 levels of ink (type 3): half the memory per pixel, so a whole page can be sharp enough to zoom into small letters. */
    fun finePage(argb: IntArray, w: Int, h: Int): ByteArray? {
        val stride = (w + 3) / 4; val px = ByteArray(stride * h); if (px.size > PIX_MAX) return null
        for (y in 0 until h) for (x in 0 until w) {
            val v = ((255 - lum(argb[y * w + x])) * 3 + 127) / 255
            px[y * stride + x / 4] = (px[y * stride + x / 4].toInt() or (v shl (6 - 2 * (x and 3)))).toByte()
        }
        val z = lz4(px); return if (z.size > PACK_MAX) null else record(3, w, h, z)
    }

    /** Whether much of a page is shades of grey (a photo, a shaded drawing), which 4 levels would spoil. The soft edges of letters do not count. */
    fun shaded(argb: IntArray, w: Int, h: Int): Boolean {
        var n = 0
        fun mid(i: Int) = lum(argb[i]) in 48..207
        for (y in 0 until h - 3 step 2) for (x in 0 until w - 3 step 2) { val i = y * w + x; if (mid(i) && mid(i + 3) && mid(i + 3 * w) && mid(i + 3 * w + 3)) n++ }
        return n * 4L > w.toLong() * h * SHADED_PERCENT / 100
    }
    private const val SHADED_PERCENT = 12
    private fun lum(p: Int) = (77 * (p shr 16 and 255) + 150 * (p shr 8 and 255) + 29 * (p and 255)) shr 8

    fun interface Jpeg { @Throws(IOException::class) fun at(quality: Int): ByteArray }

    /** A colour picture: the band shows it in 256 chosen colours. The JPEG must be w x h, baseline. */
    @Throws(IOException::class)
    fun colourPage(argb: IntArray, w: Int, h: Int, jpeg: Jpeg): ByteArray {
        if (512 + w * h > PIX_MAX) throw IOException("picture too large")
        var j: ByteArray? = null; var q = 88
        while (q >= 20) { j = jpeg.at(q); if (j.size + 4608 <= PACK_MAX) break; q -= 10 }
        if (j == null || j.size + 4608 > PACK_MAX) throw IOException("picture too large")
        val pal = palette(argb); val b = le(4608 + j.size)
        for (i in 0 until 256) { val c = if (i < pal.size) pal[i] else 0; b.putShort((((c shr 19 and 31) shl 11) or ((c shr 10 and 63) shl 5) or (c shr 3 and 31)).toShort()) }
        for (k in 0 until 4096) {
            val r = (k shr 8) * 17; val g = (k shr 4 and 15) * 17; val bl = (k and 15) * 17; var best = 0; var bd = Int.MAX_VALUE
            for (i in pal.indices) { val dr = (pal[i] shr 16 and 255) - r; val dg = (pal[i] shr 8 and 255) - g; val db = (pal[i] and 255) - bl; val d = 3 * dr * dr + 4 * dg * dg + 2 * db * db; if (d < bd) { bd = d; best = i } }
            b.put(best.toByte())
        }
        return record(2, w, h, b.put(j).array())
    }

    /** Median cut over the RGB444 cells the band's lookup can tell apart. */
    fun palette(argb: IntArray): IntArray {
        val cell = arrayOfNulls<LongArray>(4096)
        for (p in argb) { val k = (p shr 12 and 0xf00) or (p shr 8 and 0xf0) or (p shr 4 and 15); val c = cell[k] ?: LongArray(4).also { cell[k] = it }; c[0]++; c[1] += (p shr 16 and 255).toLong(); c[2] += (p shr 8 and 255).toLong(); c[3] += (p and 255).toLong() }
        val all = ArrayList<LongArray>(); for (c in cell) if (c != null) all.add(c)
        val box = ArrayList<List<LongArray>>(); box.add(all)
        while (box.size < 256) {
            var pick = -1; var ch = 1; var top = 0.0
            for (i in box.indices) {
                val b = box[i]; if (b.size < 2) continue
                var n = 0L; for (c in b) n += c[0]
                for (k in 1..3) { var lo = 256.0; var hi = -1.0; for (c in b) { val v = c[k].toDouble() / c[0]; lo = minOf(lo, v); hi = maxOf(hi, v) }; val s = (hi - lo) * Math.pow(n.toDouble(), 0.35); if (s > top) { top = s; pick = i; ch = k } }
            }
            if (pick < 0) break
            val k = ch; val b = box[pick].sortedWith { x, y -> (x[k].toDouble() / x[0]).compareTo(y[k].toDouble() / y[0]) }
            var n = 0L; var acc = 0L; for (c in b) n += c[0]
            var cut = 0; while (cut < b.size - 1 && (cut == 0 || acc + b[cut][0] <= n / 2)) acc += b[cut++][0]
            box[pick] = ArrayList(b.subList(0, cut)); box.add(ArrayList(b.subList(cut, b.size)))
        }
        val out = IntArray(box.size)
        for (i in out.indices) { var n = 0L; var r = 0L; var g = 0L; var bl = 0L; for (c in box[i]) { n += c[0]; r += c[1]; g += c[2]; bl += c[3] }; if (n > 0) out[i] = ((r / n).toInt() shl 16) or ((g / n).toInt() shl 8) or (bl / n).toInt() }
        return out
    }

    // ---- LZ4 block ----
    /** Looks through earlier places with the same 4 bytes for the longest match: slower for the phone, smaller to send, nothing changes for the band. */
    fun lz4(src: ByteArray): ByteArray {
        val out = ByteArrayOutputStream(src.size / 4 + 64); val head = IntArray(65536) { -1 }; val prev = IntArray(src.size); val n = src.size; val end = n - 12
        var anchor = 0; var i = 0; var seen = 0; val a = IntArray(2); val b = IntArray(2)
        while (i < end) {
            while (seen <= i) { val h = hash(src, seen); prev[seen] = head[h]; head[h] = seen; seen++ }
            longest(src, prev, i, a); if (a[0] < 4) { i++; continue }
            while (i + 1 < end) {                          // a longer match one byte later is worth one more literal
                while (seen <= i + 1) { val h = hash(src, seen); prev[seen] = head[h]; head[h] = seen; seen++ }
                longest(src, prev, i + 1, b); if (b[0] <= a[0] + 1) break; i++; a[0] = b[0]; a[1] = b[1]
            }
            sequence(out, src, anchor, i - anchor, i - a[1], a[0]); i += a[0]; anchor = i
            while (seen < minOf(i, end)) { val h = hash(src, seen); prev[seen] = head[h]; head[h] = seen; seen++ }
        }
        sequence(out, src, anchor, n - anchor, 0, 0); return out.toByteArray()
    }
    private fun hash(s: ByteArray, i: Int): Int = (((s[i].toInt() and 255) or ((s[i + 1].toInt() and 255) shl 8) or ((s[i + 2].toInt() and 255) shl 16) or ((s[i + 3].toInt() and 255) shl 24)) * -1640531535) ushr 16
    private fun longest(s: ByteArray, prev: IntArray, i: Int, best: IntArray) {
        best[0] = 0; val max = s.size - 5 - i; var m = prev[i]; var tries = 96
        while (m >= 0 && i - m <= 65535 && tries > 0) {
            if (best[0] > 0 && (best[0] >= max || s[m + best[0]] != s[i + best[0]])) { m = prev[m]; tries--; continue }
            var len = 0; while (len < max && s[m + len] == s[i + len]) len++
            if (len > best[0]) { best[0] = len; best[1] = m; if (len >= max || len > 2000) return }
            m = prev[m]; tries--
        }
    }
    private fun sequence(out: ByteArrayOutputStream, s: ByteArray, from: Int, lit: Int, off: Int, len: Int) {
        val m = if (off == 0) 0 else len - 4; out.write((minOf(lit, 15) shl 4) or minOf(m, 15)); if (lit >= 15) more(out, lit - 15)
        out.write(s, from, lit); if (off == 0) return
        out.write(off); out.write(off shr 8); if (m >= 15) more(out, m - 15)
    }
    private fun more(out: ByteArrayOutputStream, v0: Int) { var v = v0; while (v >= 255) { out.write(255); v -= 255 }; out.write(v) }

    /** The band's font has Latin letters only: what to show there for any title. [latin] is the title already transliterated. Cut to what the meta's title field holds. */
    fun title(latin: String, fallback: String): String {
        val b = StringBuilder(); for (c in latin.replace('_', ' ')) if (c.code in 32..126) b.append(c) else if (Character.isWhitespace(c)) b.append(' ')
        var t = b.toString().trim().replace(Regex(" +"), " "); var word = false; for (c in t) word = word or Character.isLetterOrDigit(c)
        if (!word) t = fallback
        return if (t.length > TITLE - 1) t.substring(0, TITLE - 3).trim() + ".." else t
    }
}
