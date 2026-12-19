package dev.fit3.home

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import dev.fit3.home.map.Fix

/** Approximate location is sufficient; precise permission only improves the estimate. */
fun hasLocationPermission(context: Context): Boolean =
    context.checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED ||
        context.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED

/** Select among independent providers without letting a coarse callback immediately replace a fresh GPS fix. */
class LocationSelection {
    companion object {
        const val MAX_AGE_MS = 30_000L
        const val PREFER_ACCURATE_MS = 15_000L
        /** A cached or late fix up to this old is still shown at once (see [ageAdjusted]); only [MAX_AGE_MS] counts as a "fresh fix" for the band's GPS status. */
        const val CACHED_MAX_AGE_MS = 10 * 60_000L
        private const val AGE_FREE_MS = 10_000L
        private const val AGE_GROWTH_MPS = 2.0

        /** Marks the age of a fix in the only field the band format has: the accuracy radius grows by [AGE_GROWTH_MPS] for every second beyond [AGE_FREE_MS], so an old fix shows a wide circle and (past 50 m) is not used for route matching. */
        fun ageAdjusted(fix: Fix, ageMs: Long): Fix =
            if (ageMs <= AGE_FREE_MS) fix else fix.copy(accuracyM = fix.accuracyM + (ageMs - AGE_FREE_MS) / 1000.0 * AGE_GROWTH_MPS)
    }

    private var accepted: Fix? = null
    private var acceptedAt = Long.MIN_VALUE

    @Synchronized fun hasFreshFix(nowMs: Long): Boolean = accepted != null && nowMs >= acceptedAt && nowMs - acceptedAt <= MAX_AGE_MS

    /** A fix was accepted and is no older than [CACHED_MAX_AGE_MS]: what the band already shows (an old one with a wide, age-marked circle). */
    @Synchronized fun hasUsableFix(nowMs: Long): Boolean = accepted != null && nowMs >= acceptedAt && nowMs - acceptedAt <= CACHED_MAX_AGE_MS

    @Synchronized fun hasAny(): Boolean = accepted != null

    @Synchronized fun offer(fix: Fix, elapsedMs: Long, nowMs: Long, maxAgeMs: Long = MAX_AGE_MS): Boolean {
        if (!fix.lat.isFinite() || fix.lat !in -90.0..90.0 || !fix.lon.isFinite() || fix.lon !in -180.0..180.0 ||
            !fix.accuracyM.isFinite() || fix.accuracyM < 0 || elapsedMs < 0 || elapsedMs > nowMs || nowMs - elapsedMs > maxAgeMs) return false
        val old = accepted
        if (old != null && elapsedMs < acceptedAt) return false
        if (old != null && nowMs - acceptedAt < PREFER_ACCURATE_MS && fix.accuracyM > old.accuracyM) return false
        accepted = fix
        acceptedAt = elapsedMs
        return true
    }
}
