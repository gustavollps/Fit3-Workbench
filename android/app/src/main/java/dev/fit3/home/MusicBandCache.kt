package dev.fit3.home

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

/**
 * The last completed "On the band" listing of [MusicBand.list], kept with the time it was read (like [BandAppsCache]). A missing cache means unknown, not an empty band.
 * [stale] marks a list the phone itself has since changed (a song sent, or a send that failed half way) so the screen can say it needs a new read.
 * Bounded: one preference string, at most [MusicTransfer.SLOTS] entries (a TRACK also keeps its two playlist hashes; a listing saved before they existed decodes without them).
 */
object MusicBandCache {
    data class Snapshot(val slots: List<MusicBand.Slot>, val at: Long, val stale: Boolean = false)
    private const val PREFS = "music_band_snapshot"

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
