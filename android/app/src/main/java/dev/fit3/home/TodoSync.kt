package dev.fit3.home

/** One list from the phone's to-do app: item ids parallel the texts, in display order. */
data class SourceList(val name: String, val ids: List<String>, val texts: List<String>, val done: List<Boolean> = List(ids.size) { false },
                      val openTotal: Int? = null, val doneTotal: Int? = null)

/** The phone's to-do lists. Implementations throw [SourceException] with a message fit to show. */
interface TodoSource {
    fun snapshot(): List<SourceList>
    /** Sets the completion state idempotently. Returns how many changed. */
    fun setDone(ids: List<String>, done: Boolean): Int
}
class SourceException(message: String, val kind: SyncError = SyncError.DENIED) : Exception(message)

/** What the sync remembers between runs: which snapshot the band holds and the item ids in its file order. */
data class SyncState(val snapshot: Long, val ids: List<String>, val done: List<Boolean> = List(ids.size) { false })
data class PendingSync(val state: SyncState, val hash: ByteArray) {
    companion object {
        fun forFile(state: SyncState, data: ByteArray) = PendingSync(state, hashFile(data))
    }
}
private fun hashFile(data: ByteArray): ByteArray = java.security.MessageDigest.getInstance("SHA-256").digest(data)
interface SyncStateStore {
    fun load(): SyncState?
    fun pending(): PendingSync?
    fun prepare(pending: PendingSync)
    /** Atomically promote the pending mapping and clear the journal. */
    fun promote()
    fun discardPending()
}

data class SyncReport(val marksApplied: Int, val marksNote: String, val lists: Int, val items: Int)

/**
 * The sync, in the order docs/todo-sync.md requires: read the band's marks and apply them to the phone first, then write a new snapshot.
 * A failure before the write leaves the band's file (and its marks) untouched, so the next run reads them again; setting done is idempotent.
 */
object TodoSync {
    fun run(files: BandFiles, source: TodoSource, store: SyncStateStore, nowSeconds: Long, progress: (Int) -> Unit = {}): SyncReport {
        val pending = store.pending()
        if (pending != null) {
            // A prior transfer might have succeeded even when its acknowledgement was lost.
            // Compare a digest of the complete file to determine which mapping the band uses.
            val actual = files.read(TodoFile.DAT_PATH, 1 shl 20)
            if (actual != null && hashFile(actual).contentEquals(pending.hash)) store.promote() else store.discardPending()
        }
        val old = store.load()
        var applied = 0; var note = "No earlier snapshot on the band."
        if (old != null) {
            val sav = files.read(TodoFile.SAV_PATH)
            val marks = if (sav == null || old.done.size != old.ids.size) null else TodoFile.decodeMarks(sav, old.snapshot, old.done)
            note = when {
                sav == null -> "The band had no marks."
                marks == null -> "The band's marks file was unusable or for another snapshot; ignored."
                marks.changes.isEmpty() -> "Nothing changed on the band."
                else -> "${marks.changes.size} change(s) read from the band."
            }
            if (marks != null) {
                for (done in listOf(true, false)) {
                    val ids = marks.changes.filter { it.value == done }.keys.sorted().map { old.ids[it] }
                    if (ids.isNotEmpty()) applied += source.setDone(ids, done)
                }
            }
        }
        // Limits first, so the ids stay parallel to what the band gets.
        var room = TodoFile.MAX_ITEMS
        val kept = source.snapshot().take(TodoFile.MAX_LISTS).map { l ->
            val n = minOf(l.ids.size, l.texts.size, l.done.size, TodoFile.MAX_PER_LIST, room)
            room -= n
            SourceList(l.name, l.ids.take(n), l.texts.take(n), l.done.take(n), l.openTotal, l.doneTotal)
        }
        val lists = TodoFile.forBand(kept.map { l -> TodoList(l.name, l.texts.indices.map { l.done[it] to l.texts[it] }, l.openTotal, l.doneTotal) })
        var id = nowSeconds and 0xFFFFFFFFL
        if (old != null && id == old.snapshot) id = (id + 1) and 0xFFFFFFFFL
        val data = TodoFile.encode(id, lists)
        store.prepare(PendingSync.forFile(SyncState(id, kept.flatMap { it.ids }, kept.flatMap { it.done }), data))
        progress(10)
        // A band that never ran this To-do build has no folder yet: the Storage manager creates it when it is open on the band (docs/todo-sync.md).
        BandStorageManager.withAppFolder({ p, n -> files.read(p, n) }, { p, d -> files.write(p, d) }, { Thread.sleep(it) }, "To-do") {
            files.write(TodoFile.DAT_PATH, data) { sent, _ -> progress(10 + sent * 40 / data.size) }
        }
        if (files.read(TodoFile.DAT_PATH, 1 shl 20) { done, _ -> progress(50 + minOf(done, data.size) * 49 / data.size) }?.contentEquals(data) != true) throw BandFiles.BandException("The band's copy differs from what was sent; try again.")
        store.promote()
        return SyncReport(applied, note, kept.size, kept.sumOf { it.ids.size })
    }
}
