// SPDX-License-Identifier: Apache-2.0
// Derived from fit3-reader (z4hida1i, Apache-2.0): phone/src/fit3/reader/Sync.java, ported to Kotlin and changed to the per-document meta files of watch/readermeta.h.
package dev.fit3.home

import java.io.IOException

/** The band's file service as the Reader session needs it, so the session logic runs against a pretend band in the unit tests. */
interface ReaderBand {
    /** The file's bytes, or null when it does not exist (or the band could not open it). */
    fun read(path: String, limit: Int): ByteArray?
    fun write(path: String, data: ByteArray, progress: (sent: Int, total: Int) -> Unit)
}

/**
 * One session with the band: read the library (20 meta files and the band's state file), then send or remove documents. Pure JVM.
 *
 * Write order of a document (docs/reader-app.md "Phone side"): the slot's meta marked BUSY first, then the chunks, then the final meta last, which is the commit.
 * A transfer that stops half-way leaves a BUSY meta: [tidy] (or the next [send]) releases it and the band empties the leftover chunks.
 */
class ReaderSync(private val band: ReaderBand, hint: (Int) -> Boolean = { false }, private val pause: (Long) -> Unit = { Thread.sleep(it) }) {
    /** The band looks at its metas every 3 s: time for it to stop cleaning a slot that is about to be reused. */
    var waitMs = 3500L
    val lib: ReaderFormat.Library

    /** How far a transfer got, so that a new connection can go on from there. */
    class Resume { var slot = -1; var gen = 0; var next = 0; var sent = 0L }

    /** What [send] would do, decided from the library as read: which live documents it would replace, or why it cannot be sent. */
    class Plan(val evict: List<ReaderFormat.Doc>, val result: Int)

    class Entry(val slot: Int, val gen: Int, val title: String, val pages: Int, val bytes: Long, val kind: Int, /** the page last read, from 1; 0 when the band never opened it */ val page: Int = 0)

    init {
        val docs = Array(ReaderFormat.DOCS) { ReaderFormat.Doc() }
        for (i in 0 until ReaderFormat.DOCS) {
            val path = ReaderFormat.metaPath(i)
            var raw = band.read(path, 256)
            if (raw == null && hint(i)) { pause(RETRY_MS); raw = band.read(path, 256) }       // one null is not proof that a file that was there is gone
            var d = ReaderFormat.decodeMeta(raw)
            var tries = 0
            while (raw != null && d == null && tries++ < 2) { pause(waitMs / 5); raw = band.read(path, 256); d = ReaderFormat.decodeMeta(raw) }       // a write in progress
            if (d != null) docs[i] = d
            else if (raw != null) docs[i] = ReaderFormat.Doc().also { it.flags = ReaderFormat.BUSY }     // damaged for good: handled as a half-sent document, so the band empties whatever it holds
        }
        var sb = band.read(ReaderFormat.STATE, 1024); var st = ReaderFormat.decodeState(sb)
        var tries = 0
        while (sb != null && st == null && tries++ < 2) { pause(waitMs / 5); sb = band.read(ReaderFormat.STATE, 1024); st = ReaderFormat.decodeState(sb) }
        lib = ReaderFormat.Library(docs, st)
    }

    /** The live documents, the last read or added first (the order of the band's library). */
    fun entries(): List<Entry> = (0 until ReaderFormat.DOCS).filter { lib.live(it) }.sortedByDescending { lib.rank(it) }
        .map { val d = lib.docs[it]; Entry(it, d.gen, d.title, d.pages, d.bytes.toLong() and 0xffffffffL, d.kind, if (lib.opened(it)) lib.page(it) + 1 else 0) }

    /** Writes the meta of every slot changed since the last write. */
    @Throws(IOException::class)
    fun flush() {
        for (i in lib.dirty.toList()) { band.write(ReaderFormat.metaPath(i), ReaderFormat.encodeMeta(lib.docs[i])) { _, _ -> }; lib.dirty.remove(i) }
    }

    /** After a broken transfer: hands the half-sent document to the band for cleaning. True when there was something to do. */
    @Throws(IOException::class)
    fun tidy(): Boolean { val any = lib.release(); if (any) flush(); return any }

    /** Decides, without writing anything, what sending a document of [need] bytes and [chunks] chunk files under [quota] would do. */
    fun plan(need: Long, chunks: Int, quota: Long): Plan {
        val c = lib.copy(); val before = (0 until ReaderFormat.DOCS).filter { c.live(it) }
        val result = c.begin(need, chunks, quota)
        return Plan(before.filter { !c.live(it) }.map { lib.docs[it] }, result)
    }

    @Throws(IOException::class)
    fun send(p: ReaderFormat.Packed, quota: Long, progress: (Long) -> Unit = {}, r: Resume = Resume()) {
        if (p.pages == 0) throw IOException("There is nothing to show in this file.")
        if (p.bytes > quota) throw IOException("This document needs ${mb(p.bytes)}. Raise the storage limit, or send fewer pages.")
        val d = if (r.slot < 0) null else lib.docs[r.slot]
        if (d != null && d.gen == r.gen && d.pages == p.pages && (d.flags and ReaderFormat.BUSY) == 0) return          // only the last answer was lost: it is complete
        if (d == null || d.gen != r.gen || (d.flags and ReaderFormat.BUSY) == 0) {
            r.next = 0; r.sent = 0; r.slot = -1
            val hw = IntArray(ReaderFormat.DOCS) { lib.docs[it].hw }
            val slot = lib.begin(p.bytes, p.chunkCount(), quota)
            flush()                                                         // the evicted documents' metas, then the BUSY meta of the chosen slot
            if (slot == ReaderFormat.NO_ROOM) throw IOException("There is no room for this document: it needs ${mb(p.bytes)}. Raise the storage limit, or remove a document.")
            if (slot == ReaderFormat.CLEAN_FIRST) throw IOException("The band has to free space first. Open Reader on the band, leave its list open for a minute, then send this again.")
            r.slot = slot; r.gen = lib.docs[slot].gen
            if (hw[slot] > 0) pause(waitMs)
        }
        while (r.next < p.chunkCount()) {
            val b = p.chunk(r.next, r.gen); val base = r.sent
            band.write(ReaderFormat.chunkPath(r.slot, r.next), b) { sent, _ -> progress(base + sent) }
            r.sent += b.size; r.next++
        }
        lib.commit(r.slot, p); flush()
    }

    /** The document as the user saw it: the band may have changed since the list was drawn. */
    private fun find(gen: Int): Int { for (i in 0 until ReaderFormat.DOCS) if (lib.docs[i].gen == gen && lib.live(i)) return i; throw IOException("It is no longer on the band.") }

    @Throws(IOException::class)
    fun remove(gen: Int) { lib.remove(find(gen)); lib.release(); flush() }

    companion object {
        const val RETRY_MS = 500L
        fun mb(n: Long): String = if (n < 100_000) "${maxOf(1L, n / 1000)} KB" else String.format(java.util.Locale.ROOT, "%.1f MB", n / 1e6)
    }
}
