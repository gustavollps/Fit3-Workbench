package dev.fit3.home

import dev.fit3.home.map.Fix

/** One position reading and its time on the elapsed-realtime clock (ms). */
data class LocationSample(val fix: Fix, val elapsedMs: Long)

/** The phone's location APIs, as the feeder sees them. Every method must return promptly; the returned handle cancels the request and never blocks. */
interface LocationSource {
    /** Cached readings of every provider, whatever their age. */
    fun lastKnown(): List<LocationSample>
    /** Continuous updates (modest interval) from every available provider. */
    fun updates(onSample: (LocationSample) -> Unit): AutoCloseable
    /** One quick coarse reading, if the platform offers it (otherwise a no-op handle). */
    fun quickCoarse(onSample: (LocationSample) -> Unit): AutoCloseable
}

/**
 * Gets a position to the band fast and never waits for accuracy: [start] first offers every cached reading (up to
 * [LocationSelection.CACHED_MAX_AGE_MS] old, age-marked by [LocationSelection.ageAdjusted]), then asks for one quick coarse reading and
 * subscribes to updates, which only refine. [tick] (about every few seconds) re-reads the cache while no fix was accepted, so a stuck acquisition
 * still falls back to the last known position. [stop] always cancels every pending request and never throws. Nothing here blocks.
 */
class LocationFeeder(private val source: LocationSource, private val selection: LocationSelection, private val now: () -> Long,
                     private val sink: (fix: Fix, elapsedMs: Long) -> Unit) {
    private val handles = ArrayList<AutoCloseable>()
    @Volatile private var stopped = false
    @Volatile var started = false; private set

    private fun offer(s: LocationSample) {
        val nowMs = now()
        val fix = LocationSelection.ageAdjusted(s.fix, nowMs - s.elapsedMs)
        if (selection.offer(fix, s.elapsedMs, nowMs, LocationSelection.CACHED_MAX_AGE_MS)) sink(fix, s.elapsedMs)
    }

    private fun readCache() { runCatching { source.lastKnown() }.getOrDefault(emptyList()).sortedBy { it.elapsedMs }.forEach { runCatching { offer(it) } } }

    private fun keep(open: () -> AutoCloseable) {
        val h = runCatching(open).getOrNull() ?: return
        val closeNow = synchronized(this) { if (stopped) true else { handles += h; false } }
        if (closeNow) runCatching { h.close() }
    }

    fun start() {
        synchronized(this) { if (started || stopped) return; started = true }
        readCache()
        keep { source.quickCoarse(::offer) }
        keep { source.updates(::offer) }
    }

    /** Fallback while nothing was accepted: the cache may have been filled since [start]. */
    fun tick() { if (started && !stopped && !selection.hasAny()) readCache() }

    fun stop() {
        val toClose = synchronized(this) { stopped = true; handles.toList().also { handles.clear() } }
        toClose.forEach { runCatching { it.close() } }
    }
}
