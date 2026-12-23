package dev.fit3.home

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

/**
 * The last "On the band" listing (a fresh band index, [MusicIndex.toSlots], or a full slot read, [MusicBand.list]), kept with the time it was read
 * (like [BandAppsCache]). A missing cache means unknown, not an empty band. Every verified send or removal patches its slot in place; [stale]
 * marks a list a change left in doubt (a send or removal that failed or stopped part-way) until the next read replaces it.
 * Bounded: one preference string, at most [MusicTransfer.SLOTS] entries (a TRACK also keeps its two playlist hashes; a listing saved before they existed decodes without them).
 *
 * The phone is the only writer of song slots in normal use (the band cannot delete files), so a [confirmed] listing stays valid with no time
 * limit: commands plan from it and rely on their own checks on the band, made in the session right before each write (a send's destination is
 * read again, a removal re-reads the slot header). Only a check that fails, a desync flag, a stale or missing list, or the user's Refresh reads
 * the band's scan again.
 */
object MusicBandCache {
    data class Snapshot(val slots: List<MusicBand.Slot>, val at: Long, val stale: Boolean = false)
    private const val PREFS = "music_band_snapshot"

    /** Trusted without a new band read: present, not [Snapshot.stale] and the Music section not flagged ([DesyncStore], [desynced]). No time expiry. */
    fun confirmed(s: Snapshot?, desynced: Boolean): Boolean = s != null && !s.stale && !desynced

    /** The library's mark for a song: [LAST_KNOWN] when the listing that holds it is not [confirmed] (shown dimmed). Display only: commands plan from [confirmed] listings. */
    enum class Mark { NONE, LAST_KNOWN, ON_BAND }

    fun mark(s: Snapshot?, desynced: Boolean, key: MusicDuplicates.Key): Mark = when {
        s == null || MusicDuplicates.slotOf(s.slots, key) == null -> Mark.NONE
        confirmed(s, desynced) -> Mark.ON_BAND
        else -> Mark.LAST_KNOWN
    }

    /**
     * The listing to keep after the band was read. While Music's data migration is unsettled ([migrationPending], [BandMigration.showsNotice]) the band's
     * Music reads only the new folder, so a read with no song does not show that the songs known before are gone: they stay, as [Snapshot.stale].
     */
    fun adopt(prev: Snapshot?, fresh: List<MusicBand.Slot>, now: Long, migrationPending: Boolean): Snapshot {
        fun songs(l: List<MusicBand.Slot>) = l.any { it.state == MusicBand.State.TRACK }
        return if (migrationPending && prev != null && songs(prev.slots) && !songs(fresh)) prev.copy(stale = true) else Snapshot(fresh, now)
    }

    /** The Music screen was shown: ask for the automatic check ([DesyncStore]) of a stale listing nothing has flagged yet. Not while a migration is
     * unsettled: the read could not find the old songs. */
    fun checkOnShown(s: Snapshot?, desynced: Boolean, migrationPending: Boolean): Boolean = s != null && s.stale && !desynced && !migrationPending

    /** "On the band" opened: read the band's scan quietly only when the list is not [confirmed], and at most once until a read replaces the list
     * ([triedSinceRead]), so a band that does not answer is not polled on every page switch. */
    fun refreshOnOpen(s: Snapshot?, desynced: Boolean, triedSinceRead: Boolean): Boolean = !confirmed(s, desynced) && !triedSinceRead

    /**
     * After a check in the session found a slot that is not as listed ([MusicBand.ListingChanged]; nothing was written to that slot): read the
     * band's scan once and try again, only when the listing came from the cache ([listingWasFresh] false: a scan read for this command is
     * already current) and no written song is still waiting for its check ([unverifiedWrites]; those slots' content is not known).
     */
    fun retryAfter(e: Throwable, listingWasFresh: Boolean, unverifiedWrites: Int): Boolean =
        e is MusicBand.ListingChanged && !listingWasFresh && unverifiedWrites == 0

    /**
     * The first [count] destination slots for a queue from a listing (slot i at index i, as [MusicIndex.toSlots] and [MusicBand.list] give it),
     * in the order of [MusicIndex.planFromFresh]: exact cleared markers first, then slots with no file (listed empty with no size, or past the last
     * listed slot). Occupied, unplayable and unknown-state slots are never used. Not a reservation: each destination is read again in the session.
     */
    fun plan(slots: List<MusicBand.Slot>, count: Int): MusicIndex.Plan? {
        require(count in 1..MusicTransfer.SLOTS)
        val byNumber = slots.associateBy { it.slot }
        val exact = slots.filter { it.state == MusicBand.State.EMPTY && it.fileBytes == MusicBand.TOMBSTONE.size.toLong() }.map { it.slot }.sorted()
        val none = (0 until MusicTransfer.SLOTS).filter { n -> byNumber[n].let { it == null || (it.state == MusicBand.State.EMPTY && it.fileBytes == 0L) } }
        val all = exact + none
        return if (all.size >= count) MusicIndex.Plan(all.take(count), exact.toSet()) else null
    }

    fun encode(s: Snapshot): String {
        require(s.at > 0 && s.slots.size <= MusicTransfer.SLOTS)
        val arr = JSONArray()
        s.slots.forEach { sl ->
            val o = JSONObject().put("slot", sl.slot).put("state", sl.state.name).put("bytes", sl.fileBytes)
            sl.why?.let { o.put("why", it) }
            sl.fingerprint?.let { o.put("fp1", it.hash1).put("fp2", it.hash2) }
            sl.track?.let { t ->
                o.put("title", t.title).put("artist", t.artist).put("codec", t.codec.name)
                    .put("frames", t.frames).put("ms", t.durationMs).put("complete", t.complete)
            }
            arr.put(o)
        }
        return JSONObject().put("at", s.at).put("stale", s.stale).put("slots", arr).toString()
    }

    fun decode(text: String?): Snapshot? = runCatching {
        val root = JSONObject(text ?: return null)
        val at = root.getLong("at").also { require(it > 0) }
        val arr = root.getJSONArray("slots")
        require(arr.length() <= MusicTransfer.SLOTS)
        val slots = (0 until arr.length()).map { i ->
            val o = arr.getJSONObject(i)
            val state = MusicBand.State.valueOf(o.getString("state"))
            val track = if (state == MusicBand.State.TRACK) MusicBand.Track(
                o.getString("title"), o.getString("artist"), MusicCodec.valueOf(o.getString("codec")),
                o.getLong("frames"), o.getLong("ms"), o.getBoolean("complete")) else null
            val index = o.getInt("slot").also { require(it in 0 until MusicTransfer.SLOTS) }
            val fingerprint = if (state == MusicBand.State.TRACK && o.has("fp1") && o.has("fp2")) MusicPlaylists.Entry(index, o.getInt("fp1"), o.getInt("fp2")) else null
            MusicBand.Slot(index, state, track, o.getLong("bytes"), if (o.has("why")) o.getString("why") else null, fingerprint)
        }
        Snapshot(slots, at, root.optBoolean("stale", false))
    }.getOrNull()

    fun load(ctx: Context): Snapshot? = decode(ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString("snapshot", null))

    fun save(ctx: Context, s: Snapshot) {
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString("snapshot", encode(s)).apply()
    }
}
