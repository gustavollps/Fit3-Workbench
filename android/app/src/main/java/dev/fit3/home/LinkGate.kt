package dev.fit3.home

import java.util.concurrent.CompletableFuture
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.ExecutionException
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException
import java.util.concurrent.locks.ReentrantLock

/** Who holds the band link and since when (epoch ms). */
data class LinkHolder(val label: String, val sinceMs: Long, val progress: Int? = null)

/** Where in the app the task that holds the band link is shown (the label is what the holder passed to [BandLink.use]). */
enum class LinkDestination { BAND, TILES, SHORTCUTS, BAND_APPS, MAP, TODO, HOME, SETTINGS, SETTINGS_ADVANCED;
    companion object {
        fun of(label: String): LinkDestination = when {
            label == "Tiles" -> TILES
            label == "Shortcuts" -> SHORTCUTS
            label == "Band apps" -> BAND_APPS
            label == "Band face" -> BAND
            label == "To-do sync" -> TODO
            label == "Home controls result" -> HOME
            label.startsWith("Band data check") || label == CallNameLink.WHO -> SETTINGS
            label.startsWith("GPS ") || label.startsWith("Map ") -> MAP
            else -> SETTINGS_ADVANCED // "Band install/read (...)" is the PC tool; "Position probe" and unknown holders: Settings > Advanced
        }
    }
}

/** Pure texts about the holder, shared by every screen and by the band-install result. */
object LinkText {
    private fun since(h: LinkHolder, nowMs: Long, zone: java.util.TimeZone): String {
        val f = java.text.SimpleDateFormat("HH:mm", java.util.Locale.ROOT).apply { timeZone = zone }
        val min = ((nowMs - h.sinceMs) / 60_000).coerceAtLeast(0)
        return "since ${f.format(java.util.Date(h.sinceMs))}, ${if (min < 1) "under 1 min" else "$min min"}"
    }
    /** " 42%" when the holder reports progress, else nothing. */
    private fun pct(h: LinkHolder) = h.progress?.let { " $it%" } ?: ""
    /** The BAND_BUSY message. */
    fun busy(h: LinkHolder?, nowMs: Long, zone: java.util.TimeZone = java.util.TimeZone.getDefault()): String =
        if (h == null) "Another band transfer holds the link." else "The band link is held by ${h.label}${pct(h)} (${since(h, nowMs, zone)})"
    /** The status line of the app and of `scripts/band-install holder`. */
    fun status(h: LinkHolder?, nowMs: Long, zone: java.util.TimeZone = java.util.TimeZone.getDefault()): String =
        if (h == null) "Band link: free" else "Band link: held by ${h.label}${pct(h)} (${since(h, nowMs, zone)})"
}

/**
 * Short jobs that the holder of the link runs for others between its own file operations: [submit] from any thread,
 * [drain] only by the holder thread and only between complete file operations. Closed (the default) it takes nothing.
 * A newer job with the same key replaces a still waiting older one (latest wins); the older caller gets the newer result.
 */
class JobQueue<F> {
    class Job<F>(val key: String?, val work: (F) -> Any?) { val result = CompletableFuture<Any?>() }
    /** Pending jobs were failed because the holder released the link before running them. */
    class HolderEnded : RuntimeException("the link holder ended")
    private val jobs = ArrayList<Job<F>>()
    private var open = false

    @Synchronized fun open() { open = true }
    @Synchronized fun submit(key: String?, work: (F) -> Any?): Job<F>? {
        if (!open) return null
        val job = Job(key, work)
        if (key != null) jobs.removeAll { old -> (old.key == key).also { if (it) job.result.whenComplete { v, e -> if (e != null) old.result.completeExceptionally(e) else old.result.complete(v) } } }
        jobs += job
        return job
    }
    /** True when the job had not started and is now removed. */
    @Synchronized fun cancel(job: Job<F>): Boolean = jobs.remove(job)
    @Synchronized private fun pop(): Job<F>? = if (jobs.isEmpty()) null else jobs.removeAt(0)
    val size: Int get() = synchronized(this) { jobs.size }
    /** Runs everything queued, in order. A job failure goes to its caller; an IOException (the session is broken) also ends the drain and propagates. */
    fun drain(files: F) {
        while (true) {
            val job = pop() ?: return
            try { job.result.complete(job.work(files)) }
            catch (e: Throwable) { job.result.completeExceptionally(e); if (e is java.io.IOException) throw e }
        }
    }
    @Synchronized fun close() { open = false; jobs.forEach { it.result.completeExceptionally(HolderEnded()) }; jobs.clear() }
}

/**
 * One holder of the link at a time, with a label. A holder that [drains][run] lets short callers that accept it
 * ([run]'s viaHolder) run inside its session instead of failing. [F] is the file API of the session (BandFiles).
 */
class LinkGate<F>(private val clock: () -> Long = { System.currentTimeMillis() }) {
    /** A cooperative holder throws this only between complete file operations. */
    class Yield : RuntimeException()
    private val lock = ReentrantLock(true)
    private val waiting = Object()
    private var exclusiveWaiters = 0
    internal val waitingExclusive: Int get() = synchronized(waiting) { exclusiveWaiters }
    private val queue = JobQueue<F>()
    @Volatile var holder: LinkHolder? = null; private set
    val listeners = CopyOnWriteArrayList<() -> Unit>()
    val busy: Boolean get() = lock.isLocked
    private fun changed() = listeners.forEach { runCatching { it() } }
    private fun busyError() = LinkException(SyncError.BAND_BUSY, LinkText.busy(holder, clock()))

    /** Report only from the owning session thread, preventing stale background updates from replacing another holder's progress. */
    fun reportProgress(percent: Int?) {
        if (!lock.isHeldByCurrentThread) return
        val current = holder ?: return
        val value = percent?.coerceIn(0, 100)
        if (current.progress == value) return
        holder = current.copy(progress = value)
        changed()
    }

    /** Called by the holder between complete file operations; a no-op when nothing is queued. */
    fun drain(files: F) {
        synchronized(waiting) { if (exclusiveWaiters > 0) throw Yield() }
        queue.drain(files)
    }

    /**
     * Runs [work] in the session [open] makes. When the link is held: a [viaHolder] caller (key = latest-wins key) asks the holder
     * to run [work] inside its session if that holder drains; every other caller waits up to [lockWaitMs], then fails with BAND_BUSY naming the holder.
     * [drains]: this caller will call [drain] regularly while it holds the link.
     */
    @Suppress("UNCHECKED_CAST")
    fun <T> run(who: String, lockWaitMs: Long, drains: Boolean, viaHolder: Boolean, key: String?, open: ((F) -> T) -> T, work: (F) -> T): T {
        // A yielding holder must not reacquire ahead of a caller that requested the yield,
        // including the interval before that caller has entered the lock's wait queue.
        if (drains) synchronized(waiting) {
            val deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(lockWaitMs)
            while (exclusiveWaiters > 0) {
                val left = deadline - System.nanoTime()
                if (left <= 0) throw busyError()
                TimeUnit.NANOSECONDS.timedWait(waiting, left)
            }
        }
        if (!lock.tryLock(0, TimeUnit.MILLISECONDS)) {
            if (viaHolder) {
                val job = queue.submit(key, work as (F) -> Any?)
                if (job != null) {
                    try { return job.result.get(lockWaitMs, TimeUnit.MILLISECONDS) as T }
                    catch (e: TimeoutException) {
                        if (queue.cancel(job)) throw busyError()
                        try { return job.result.get(30_000, TimeUnit.MILLISECONDS) as T } catch (_: TimeoutException) { throw busyError() }
                    } catch (e: ExecutionException) {
                        if (e.cause !is JobQueue.HolderEnded) throw e.cause ?: e   // the holder ended first: take the link ourselves below
                    }
                }
            }
            synchronized(waiting) { exclusiveWaiters++ }
            try {
                if (!lock.tryLock(lockWaitMs, TimeUnit.MILLISECONDS)) throw busyError()
            } finally {
                synchronized(waiting) { exclusiveWaiters--; waiting.notifyAll() }
            }
        }
        holder = LinkHolder(who, clock()); if (drains) queue.open(); changed()
        try { return open(work) } finally { queue.close(); holder = null; lock.unlock(); changed() }
    }
}
