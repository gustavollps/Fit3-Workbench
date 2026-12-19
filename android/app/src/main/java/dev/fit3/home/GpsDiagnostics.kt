package dev.fit3.home

import android.app.ActivityManager
import android.content.Context
import android.location.LocationManager

/**
 * What the last GPS feed saw, as one short line a remote user can read out when no fix arrives (shown with the "GPS unavailable" notice on the
 * Map page and logged as `GpsDiagnostics`). It separates the usual causes without touching the phone: a provider that never delivered a sample,
 * a request that threw, a feed started while the app was in the background, a missing "all the time" location permission.
 */
object GpsDiagnostics {
    const val FUSED = "fused"   // LocationManager.FUSED_PROVIDER, Android 12 (API 31) and up

    /**
     * Android 12+ with a fused provider: fused (plus GPS with precise permission, which adds nothing risky and keeps the satellite path).
     * Otherwise the default pair: network, plus GPS with precise permission. Only providers the phone lists.
     */
    fun chooseProviders(sdk: Int, all: List<String>, fine: Boolean): List<String> {
        val base = if (sdk >= 31 && FUSED in all) FUSED else LocationManager.NETWORK_PROVIDER
        return listOf(base, LocationManager.GPS_PROVIDER).filter { it in all && (it != LocationManager.GPS_PROVIDER || fine) }
    }

    private val lock = Any()
    private var header = ""
    private var chosen = ""
    private val samples = LinkedHashMap<String, Int>()
    private val failures = LinkedHashMap<String, String>()

    fun begin(context: Context, replay: Boolean) = synchronized(lock) {
        samples.clear(); failures.clear(); chosen = ""
        val info = ActivityManager.RunningAppProcessInfo().also { runCatching { ActivityManager.getMyMemoryState(it) } }
        // 100 = the app was on screen when the feed started; 125 or more = started from the background (the band's request).
        val perms = AppPermissions.missingForGps(context).joinToString(",") { it.name.lowercase() }.ifEmpty { "none" }
        header = "API ${android.os.Build.VERSION.SDK_INT}${if (replay) " replay" else ""} · start importance ${info.importance} · missing: $perms"
    }

    fun providersChosen(used: List<String>, all: List<String>) = synchronized(lock) {
        chosen = "use ${used.joinToString(",").ifEmpty { "none" }} of ${all.joinToString(",").ifEmpty { "none" }}"
    }

    fun requested(provider: String, failure: String?) = synchronized(lock) { if (failure != null) failures[provider] = failure }

    fun sample(provider: String) = synchronized(lock) { samples[provider] = (samples[provider] ?: 0) + 1 }

    fun summary(): String = synchronized(lock) {
        if (header.isEmpty()) return ""
        val got = if (samples.isEmpty()) "no samples" else samples.entries.joinToString(", ") { "${it.key} ${it.value}" }
        val fail = if (failures.isEmpty()) "" else " · failed: " + failures.entries.joinToString(", ") { "${it.key} ${it.value}" }
        "$header · $chosen · $got$fail"
    }
}
