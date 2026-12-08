package dev.fit3.home

import android.content.Context
import android.app.KeyguardManager

/** The companion owns the checklist; sync works directly against its private store. */
class LocalTodoSource(context: Context) : TodoSource {
    private val context = context.applicationContext
    private val store = NotesStore.get(this.context)

    private fun checkUnlocked() {
        if ((context.getSystemService(Context.KEYGUARD_SERVICE) as? KeyguardManager)?.isDeviceLocked == true)
            throw SourceException("Unlock your phone to sync to-do lists.", SyncError.PHONE_LOCKED)
    }

    override fun snapshot(): List<SourceList> = synchronized(store) {
        checkUnlocked()
        store.ensureFixedLists()
        val lists = store.lists().map { info ->
            val items = store.items(info.id())
            SourceList(info.name(), items.map { it.id() }, items.map { it.text() }, items.map { it.done() }, info.open(), info.done())
        }
        selectForBand(lists)
    }

    override fun setDone(ids: List<String>, done: Boolean): Int = synchronized(store) {
        checkUnlocked()
        var changed = 0
        for (id in ids.distinct()) {
            val item = store.item(id) ?: continue
            if (item.done() == done) continue
            val saved = store.saveItem(id, item.text(), done, item.due(), item.remindAt())
            ListReminders.sync(context, saved)
            changed++
        }
        changed
    }
}

/** Match the watch limits while giving open items priority across all lists. */
internal fun selectForBand(source: List<SourceList>): List<SourceList> {
    val lists = source.take(TodoFile.MAX_LISTS)
    val selected = lists.map { mutableSetOf<Int>() }
    var room = TodoFile.MAX_ITEMS
    for (done in listOf(false, true)) {
        for (i in lists.indices) {
            val list = lists[i]
            val count = minOf(list.ids.size, list.texts.size, list.done.size)
            for (index in 0 until count) {
                if (room == 0 || selected[i].size >= TodoFile.MAX_PER_LIST) break
                if (list.done[index] == done && selected[i].add(index)) room--
            }
        }
    }
    return lists.mapIndexed { i, list ->
        val positions = selected[i].sorted()
        SourceList(list.name, positions.map { list.ids[it] }, positions.map { list.texts[it] }, positions.map { list.done[it] }, list.openTotal, list.doneTotal)
    }
}
