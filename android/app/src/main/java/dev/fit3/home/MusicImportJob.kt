package dev.fit3.home

import java.util.concurrent.CopyOnWriteArrayList

/**
 * Progress of the MP3 import queue, readable from any screen: the top bar in [MainActivity] shows it while no band session is open.
 * Written from the worker thread; listeners are called on that thread and must hop to the UI thread themselves.
 */
object MusicImportJob {
    data class State(val total: Int, val index: Int, val name: String, val percent: Int)
    @Volatile var state: State? = null; private set
    val listeners = CopyOnWriteArrayList<() -> Unit>()

    /** Overall percent of a queue: finished files plus the current file's own [filePercent]. */
    fun overall(index: Int, total: Int, filePercent: Int): Int =
        if (total <= 0) 0 else ((index.coerceIn(0, total) * 100L + filePercent.coerceIn(0, 100)) / total).toInt().coerceIn(0, 100)

    /** [index] is the zero-based file now converting. */
    fun update(total: Int, index: Int, name: String, filePercent: Int) {
        val next = State(total, index, name, if (index >= total) 100 else overall(index, total, filePercent))
        if (next == state) return
        state = next; listeners.forEach { it() }
    }
    fun finish() { state = null; listeners.forEach { it() } }
}
