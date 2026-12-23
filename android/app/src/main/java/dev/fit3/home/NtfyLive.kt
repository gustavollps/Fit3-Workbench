package dev.fit3.home

import java.text.Normalizer

/**
 * The list of ntfy notifications that are alive on the phone now, as the band's ntfy viewer reads it from `/user/appdata/ntfy/live.bin`
 * (layout: `watch/ntfy_notices.h`, `NY_LIVE_PATH`). Pure, so it runs in plain JVM tests.
 */
object NtfyLive {
    const val MAX = 10
    const val LABEL = 40                       // NY_LABEL, with its NUL
    const val ITEM_BYTES = 16 + LABEL          // NY_ITEM_BYTES

    class Entry(val whenMs: Long, val title: String?, val text: String?, val hasPicture: Boolean)

    /** Printable ASCII only (the band font has no emoji or accents; they would show as squares), blanks collapsed. */
    fun fold(s: String?): String =
        Normalizer.normalize(s ?: "", Normalizer.Form.NFD).filter { it.code in 32..126 }.replace(Regex(" +"), " ").trim()

    /** One band row per entry: the text (else the title), without the words every entry starts with, "- " ahead of an entry with no picture, at most [LABEL]-1 characters. */
    fun labels(entries: List<Entry>): List<String> {
        val base = entries.map { fold(it.text).ifEmpty { fold(it.title) } }
        var cut = 0
        if (base.size > 1) {
            val first = base[0]
            var n = 0
            while (n < first.length && base.all { n < it.length && it[n] == first[n] }) n++
            cut = first.lastIndexOf(' ', n - 1).let { if (it >= 0 && n > 0) it + 1 else 0 }
            if (base.any { it.length <= cut }) cut = 0
        }
        return entries.mapIndexed { i, e -> ((if (e.hasPicture) "" else "- ") + base[i].substring(cut)).take(LABEL - 1) }
    }

    /** The file: the newest [MAX] entries, each with its time and the title and text hashes the band sends back in `NTFY PHOTO`. */
    fun encode(nonce: Int, entries: List<Entry>, noAccess: Boolean = false): ByteArray {
        val list = entries.sortedByDescending { it.whenMs }.take(MAX)
        val labels = labels(list)
        val out = java.io.ByteArrayOutputStream()
        fun u32(v: Long) { for (i in 0..3) out.write(((v shr (8 * i)) and 0xff).toInt()) }
        out.write("NLV1".toByteArray(Charsets.US_ASCII))
        out.write(nonce and 0xff); out.write((nonce shr 8) and 0xff); out.write(list.size); out.write(if (noAccess) 1 else 0)
        list.forEachIndexed { i, e ->
            u32(e.whenMs and 0xffffffffL); u32((e.whenMs shr 32) and 0xffffffffL)
            u32(WhatsAppPhotoSelection.fingerprint(e.title ?: "")); u32(WhatsAppPhotoSelection.textFingerprint(e.text ?: ""))
            val l = labels[i].toByteArray(Charsets.US_ASCII)
            out.write(l); repeat(LABEL - l.size) { out.write(0) }
        }
        return out.toByteArray()
    }
}
