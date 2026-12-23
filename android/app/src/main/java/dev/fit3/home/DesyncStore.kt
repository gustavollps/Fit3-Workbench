package dev.fit3.home

import android.content.Context
import org.json.JSONObject
import java.util.concurrent.CopyOnWriteArrayList

/** The kinds of band data the phone keeps a copy of (a cache the app trusts between reads). [title] is the user-facing name. */
enum class BandSection(val id: String, val title: String) {
    APPS("apps", "Band apps"),
    TILES("tiles", "Tiles"),
    SHORTCUTS("shortcuts", "Shortcuts"),
    MUSIC("music", "Music songs"),
    PLAYLISTS("playlists", "Playlists"),
    MAPS("maps", "Maps"),
    FACE("face", "Watch face"),
    LIBS("libs", "Libraries");

    companion object { fun of(id: String): BandSection? = values().firstOrNull { it.id == id } }
}

/**
 * Where the phone's copy of a section may differ from the band, and what to do about it, as pure logic with the time injected.
 * A flag means "the cache of this section is not to be trusted until a full read has replaced it". The flag stays until a read succeeds;
 * the automatic check ([BandDataCheckJob.tick]) is bounded by [nextAutoAt]: a settling time after the flag, then at most one attempt per
 * [RATE_MS], doubling after every failed attempt up to [MAX_BACKOFF_MS]. The time of the last automatic attempt outlives the flag, so a band that
 * keeps getting flagged right after a successful check cannot make the phone check in a loop.
 */
object DesyncPolicy {
    /** A flag raised by a failed user action waits this long before the first automatic check, so the user can retry first. */
    const val SETTLE_MS = 30_000L
    /** The least time between two automatic checks of one section. */
    const val RATE_MS = 10 * 60_000L
    const val MAX_BACKOFF_MS = 2 * 60 * 60_000L

    data class Flag(val since: Long, val reason: String, val failures: Int = 0, val error: String? = null)
    data class State(val flags: Map<BandSection, Flag> = emptyMap(), val lastAuto: Map<BandSection, Long> = emptyMap())

    /** Sets the flag. A section that is flagged already keeps its first time and failure count (the rate limit must not restart), with the newest reason. */
    fun flag(s: State, section: BandSection, now: Long, reason: String): State {
        val old = s.flags[section]
        return s.copy(flags = s.flags + (section to (old?.copy(reason = reason) ?: Flag(now, reason))))
    }

    fun clear(s: State, section: BandSection): State = if (section in s.flags) s.copy(flags = s.flags - section) else s

    /** A check that was tried and failed: keeps the flag with the note, counts the failure. [auto]: also spends the automatic attempt. */
    fun failed(s: State, section: BandSection, now: Long, error: String, auto: Boolean): State {
        val old = s.flags[section] ?: return s
        val next = s.copy(flags = s.flags + (section to old.copy(failures = old.failures + 1, error = error)))
        return if (auto) next.copy(lastAuto = next.lastAuto + (section to now)) else next
    }

    /** An automatic check that read the band successfully: the flag goes, the attempt is spent. */
    fun succeededAuto(s: State, section: BandSection, now: Long): State = clear(s, section).let { it.copy(lastAuto = it.lastAuto + (section to now)) }

    fun backoff(failures: Int): Long {
        var wait = RATE_MS
        repeat((failures - 1).coerceIn(0, 10)) { wait = (wait * 2).coerceAtMost(MAX_BACKOFF_MS) }
        return wait
    }

    /** The earliest time an automatic check of the flagged [section] may start; null when it is not flagged. */
    fun nextAutoAt(s: State, section: BandSection): Long? {
        val f = s.flags[section] ?: return null
        val settled = f.since + SETTLE_MS
        val last = s.lastAuto[section] ?: return settled
        return maxOf(settled, last + backoff(f.failures))
    }

    /** The flagged sections whose automatic check may start at [now], oldest flag first. */
    fun due(s: State, now: Long): List<BandSection> =
        s.flags.entries.sortedBy { it.value.since }.map { it.key }.filter { (nextAutoAt(s, it) ?: Long.MAX_VALUE) <= now }

    private fun noun(s: BandSection) = when (s) {
        BandSection.APPS -> "The band apps list"
        BandSection.TILES -> "The tile settings"
        BandSection.SHORTCUTS -> "The shortcut settings"
        BandSection.MUSIC -> "The music list"
        BandSection.PLAYLISTS -> "The playlists"
        BandSection.MAPS -> "The map slot names"
        BandSection.FACE -> "The watch face picture"
        BandSection.LIBS -> "The library records"
    }

    /** The warning text for the flagged ones among [sections] (one line each), null when none is flagged. [checking]: sections a check is reading right now. */
    fun warning(s: State, sections: Collection<BandSection>, checking: Set<BandSection>): String? =
        BandSection.values().filter { it in sections && it in s.flags }.map { section ->
            val f = s.flags.getValue(section)
            noun(section) + " may be out of date. " + when {
                section in checking -> "Checking…"
                f.error != null -> "The last check failed (${f.error}). Try Check band data in Settings."
                else -> "It will be checked when the band is free."
            }
        }.takeIf { it.isNotEmpty() }?.joinToString("\n")

    fun encode(s: State): String {
        val flags = JSONObject(); s.flags.forEach { (k, f) -> flags.put(k.id, JSONObject().put("since", f.since).put("reason", f.reason).put("failures", f.failures).also { o -> f.error?.let { o.put("error", it) } }) }
        val last = JSONObject(); s.lastAuto.forEach { (k, t) -> last.put(k.id, t) }
        return JSONObject().put("flags", flags).put("lastAuto", last).toString()
    }

    /** Unknown sections and malformed entries are dropped; an unreadable text is an empty state. */
    fun decode(text: String?): State = runCatching {
        val root = JSONObject(text ?: return State())
        val flags = HashMap<BandSection, Flag>(); val last = HashMap<BandSection, Long>()
        root.optJSONObject("flags")?.let { o -> o.keys().forEach { id ->
            val section = BandSection.of(id) ?: return@forEach
            runCatching { o.getJSONObject(id) }.getOrNull()?.let { f ->
                flags[section] = Flag(f.getLong("since"), f.optString("reason", ""), f.optInt("failures", 0), if (f.has("error")) f.getString("error") else null)
            }
        } }
        root.optJSONObject("lastAuto")?.let { o -> o.keys().forEach { id -> BandSection.of(id)?.let { s -> last[s] = o.optLong(id, 0) } } }
        State(flags, last)
    }.getOrDefault(State())
}

/**
 * The persistent per-section desync flags ([DesyncPolicy]) in one small preference string: at most one entry per [BandSection]. Screens show a warning
 * while a section is flagged, and the trust windows (the hub table hint; the Music tab's "on the band" marks, dimmed) treat a flagged section as untrusted.
 * Raising a flag is cheap and may happen on any thread; [listeners] run on the calling thread.
 */
object DesyncStore {
    private const val PREFS = "band_desync"
    private val listeners = CopyOnWriteArrayList<() -> Unit>()
    fun addListener(l: () -> Unit) { listeners.add(l) }
    fun removeListener(l: () -> Unit) { listeners.remove(l) }
    private fun changed() = listeners.forEach { runCatching { it() } }

    private fun prefs(ctx: Context) = ctx.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
    @Synchronized fun state(ctx: Context): DesyncPolicy.State = DesyncPolicy.decode(prefs(ctx).getString("state", null))
    @Synchronized private fun update(ctx: Context, change: (DesyncPolicy.State) -> DesyncPolicy.State) {
        val old = state(ctx); val next = change(old)
        if (next != old) { prefs(ctx).edit().putString("state", DesyncPolicy.encode(next)).apply(); changed() }
    }

    fun isFlagged(ctx: Context, section: BandSection) = section in state(ctx).flags
    fun flag(ctx: Context, section: BandSection, reason: String, now: Long = System.currentTimeMillis()) = update(ctx) { DesyncPolicy.flag(it, section, now, reason) }
    /** A full read of the section has replaced the cache: no longer in doubt. */
    fun clear(ctx: Context, section: BandSection) = update(ctx) { DesyncPolicy.clear(it, section) }
    fun failed(ctx: Context, section: BandSection, error: String, auto: Boolean, now: Long = System.currentTimeMillis()) = update(ctx) { DesyncPolicy.failed(it, section, now, error, auto) }
    fun succeededAuto(ctx: Context, section: BandSection, now: Long = System.currentTimeMillis()) = update(ctx) { DesyncPolicy.succeededAuto(it, section, now) }
}
