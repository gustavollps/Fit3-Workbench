package dev.fit3.home

import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

/** One checklist as the band shows it. Items are (done, text) in display order. */
data class TodoList(val name: String, val items: List<Pair<Boolean, String>>, val openTotal: Int? = null, val doneTotal: Int? = null)

/** What the band changed since a snapshot: item indexes (across lists, file order) and their new done state. */
data class TodoMarks(val snapshot: Long, val changes: Map<Int, Boolean>)

/** Formats of `todo.dat` (phone to band) and `todo.sav` (band to phone), in [DIR]; spec and golden bytes in docs/todo-sync.md. */
object TodoFile {
    const val MAX_LISTS = 8
    const val MAX_ITEMS = 600    // across all lists; 600 x 162 + 8 lists x 30 + 20 = 97,460 < MAX_FILE: every text can keep its full length
    const val MAX_PER_LIST = 200
    const val NAME_MAX = 24
    const val TEXT_MAX = 160     // the band shows the first 40 bytes on the items screen and the rest on the item screen
    const val MAX_FILE = 102400
    /** The To-do app's data folder (watch/tododir.h `TODO_DIR`), created by the band app when it first runs: the lists the phone writes and the marks the band saves. */
    const val DIR = "${BandFiles.APPDATA_DIR}/todo"
    const val DAT_PATH = "$DIR/todo.dat"
    const val SAV_PATH = "$DIR/todo.sav"

    private fun crc(b: ByteArray, n: Int) = CRC32().apply { update(b, 0, n) }.value

    /** The snapshot file. Throws IllegalArgumentException when the lists do not fit the band's limits. */
    fun encode(snapshot: Long, lists: List<TodoList>): ByteArray {
        require(snapshot in 0..0xFFFFFFFFL) { "snapshot id" }
        require(lists.size <= MAX_LISTS) { "at most $MAX_LISTS lists" }
        val total = lists.sumOf { it.items.size }
        require(total <= MAX_ITEMS) { "at most $MAX_ITEMS items" }
        val extended = lists.any { it.openTotal != null || it.doneTotal != null }
        require(lists.all { if (extended) it.openTotal != null && it.doneTotal != null else it.openTotal == null && it.doneTotal == null }) { "inconsistent list totals" }
        val out = java.io.ByteArrayOutputStream()
        out.write(ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN)
            .put((if (extended) "TDO2" else "TDO1").toByteArray(Charsets.US_ASCII)).putInt(snapshot.toInt()).put(lists.size.toByte()).put(0)
            .putShort(total.toShort()).putShort(0).putShort(0).array())
        for (list in lists) {
            val name = text(list.name, NAME_MAX, "list name")
            require(list.items.size <= MAX_PER_LIST) { "at most $MAX_PER_LIST items per list" }
            out.write(name.size); out.write(name); out.write(list.items.size)
            if (extended) {
                val open = list.openTotal!!; val done = list.doneTotal!!
                require(open in list.items.count { !it.first }..65535 && done in list.items.count { it.first }..65535) { "invalid list totals" }
                out.write(ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putShort(open.toShort()).putShort(done.toShort()).array())
            }
            for ((done, item) in list.items) { val t = text(item, TEXT_MAX, "item"); out.write(if (done) 1 else 0); out.write(t.size); out.write(t) }
        }
        val body = out.toByteArray()
        require(body.size + 4 <= MAX_FILE) { "file too large" }
        return body + ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putInt(crc(body, body.size).toInt()).array()
    }

    /** UTF-8 of [s], with control characters dropped and cut at a character boundary to at most [max] bytes; never empty. */
    fun fit(s: String, max: Int): String {
        val clean = s.filter { !it.isISOControl() }.trim().ifEmpty { "-" }
        val sb = StringBuilder(); var bytes = 0
        var i = 0
        while (i < clean.length) {
            val cp = clean.codePointAt(i); val n = Character.charCount(cp)
            val size = String(Character.toChars(cp)).toByteArray(Charsets.UTF_8).size
            if (bytes + size > max) break
            sb.appendCodePoint(cp); bytes += size; i += n
        }
        return sb.toString().ifEmpty { "-" }
    }

    /** Plain-ASCII form for a band whose font may lack accents (the emulator's does): "Pão" becomes "Pao"; what has no base letter becomes "?". Format and parser still accept full UTF-8. */
    fun fold(s: String): String = java.text.Normalizer.normalize(s, java.text.Normalizer.Form.NFD)
        .filter { Character.getType(it) != Character.NON_SPACING_MARK.toInt() }
        .map { if (it.code in 0x20..0x7e) it else if (it.isISOControl()) ' ' else '?' }.joinToString("")

    /** The lists as the band should get them: accents folded (the band's font has none), controls dropped, cut to the limits, empty names and texts made "-".
     *  Every text keeps up to [TEXT_MAX] bytes: [MAX_ITEMS] full-length items always fit in [MAX_FILE], so nothing is shortened to make room. */
    fun forBand(lists: List<TodoList>): List<TodoList> = lists.take(MAX_LISTS).let { ls ->
        var room = MAX_ITEMS
        ls.map { l ->
            val items = l.items.take(minOf(MAX_PER_LIST, room)).also { room -= it.size }
            TodoList(fit(fold(l.name), NAME_MAX), items.map { (d, t) -> d to fit(fold(t), TEXT_MAX) }, l.openTotal, l.doneTotal)
        }
    }

    private fun text(s: String, max: Int, what: String): ByteArray {
        val b = s.toByteArray(Charsets.UTF_8)
        require(b.isNotEmpty() && b.size <= max && s.none { it.isISOControl() }) { "$what must be 1..$max bytes of text" }
        return b
    }

    /** The band's marks for [snapshot], or null when the file is damaged, belongs to another snapshot or contradicts [items]. */
    fun decodeMarks(data: ByteArray, snapshot: Long, snapshotDone: List<Boolean>): TodoMarks? {
        val n = snapshotDone.size
        val nb = (n + 7) / 8
        if (n > MAX_ITEMS || data.size != 12 + 2 * nb + 4) return null
        val b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN)
        if (String(data, 0, 4, Charsets.US_ASCII) != "TDM1") return null
        if (b.getInt(data.size - 4).toLong() and 0xFFFFFFFFL != crc(data, data.size - 4)) return null
        if (b.getInt(4).toLong() and 0xFFFFFFFFL != snapshot || (b.getShort(8).toInt() and 0xFFFF) != n || b.getShort(10).toInt() != 0) return null
        fun bit(base: Int, i: Int) = (data[base + i / 8].toInt() shr (i % 8)) and 1 == 1
        for (i in n until nb * 8) if (bit(12, i) || bit(12 + nb, i)) return null
        val changes = LinkedHashMap<Int, Boolean>()
        for (i in 0 until n) {
            val done = bit(12, i); val changed = bit(12 + nb, i)
            if (changed != (done != snapshotDone[i])) return null
            if (changed) changes[i] = done
        }
        return TodoMarks(snapshot, changes)
    }
}
