package dev.fit3.home

import java.lang.ref.WeakReference

/** Main-thread registry: a job and its result survive Activity recreation. */
object BandUiJobs {
    interface Listener { fun bandJobChanged() }
    private val listeners = ArrayList<WeakReference<Listener>>()
    var running = false; private set
    var owner = ""; private set
    var message = ""; private set
    var error = false; private set
    /** True when the last result is that of a command that writes to the band (save/install/remove), as opposed to a read. */
    var command = false; private set
    /** Counts finished jobs, so a screen can tell a new result from one it already showed. */
    var revision = 0; private set
    /** 0..100 while a job reports its progress, -1 when it does not (a bar without a figure). Reset by every [begin]. */
    var progress = -1; private set
    fun reportProgress(percent: Int, text: String) {
        if (!running) return
        if (percent == progress && text == message) return
        progress = percent.coerceIn(0, 100); message = text; notifyListeners()
    }
    /** Position in a queue of band-app actions ("Action 2 of 5"); total 0 or 1 means no queue. Each action keeps its own [progress]. */
    var queueStep = 0; private set
    var queueTotal = 0; private set
    /** Redraws only during a job: between jobs [begin] redraws, and a redraw after the last one would wipe the result glow on its button. */
    fun setQueue(step: Int, total: Int) { if (step == queueStep && total == queueTotal) return; queueStep = step; queueTotal = total; if (running) notifyListeners() }
    fun queueText(): String? = if (queueTotal > 1 && queueStep in 1..queueTotal) "Action $queueStep of $queueTotal" else null
    var appTable: List<BandInstall.Slot?>? = null
    var replacement: Pair<BandApps.Entry, List<BandInstall.Slot?>>? = null

    /** A fresh read/install/removal supersedes picker caches; null means no band table has been read yet. */
    fun installedNames(cached: List<String?>): List<String?> = appTable?.map { it?.name } ?: cached

    fun observe(listener: Listener) {
        listeners.removeAll { it.get() == null || it.get() === listener }
        listeners.add(WeakReference(listener))
    }
    /** Tells every screen to redraw (the phone's copies of the band's data were replaced by a check). Main thread. */
    fun refreshAll() = notifyListeners()
    fun remove(listener: Listener) { listeners.removeAll { it.get() == null || it.get() === listener } }
    fun begin(who: String, text: String): Boolean {
        if (running) return false
        running = true; owner = who; message = text; error = false; command = false; progress = -1
        notifyListeners(); return true
    }
    fun finish(text: String, isError: Boolean = false, isCommand: Boolean = false) {
        running = false; progress = -1; message = text; error = isError; command = isCommand; revision++; notifyListeners()
    }
    private fun notifyListeners() {
        val active = listeners.mapNotNull { it.get() }
        listeners.removeAll { it.get() == null }
        active.forEach { it.bandJobChanged() }
    }
}
