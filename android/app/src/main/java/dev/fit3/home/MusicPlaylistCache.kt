package dev.fit3.home

import android.content.Context
import android.util.Base64

/** Last successfully read or verified playlist file. Missing means unknown. */
object MusicPlaylistCache {
    private const val PREFS = "music_playlists_snapshot"
    fun load(ctx: Context): List<MusicPlaylists.ListEntry>? = runCatching {
        val encoded = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString("data", null) ?: return null
        MusicPlaylists.decode(Base64.decode(encoded, Base64.NO_WRAP))
    }.getOrNull()
    fun save(ctx: Context, lists: List<MusicPlaylists.ListEntry>) {
        val encoded = Base64.encodeToString(MusicPlaylists.encode(lists), Base64.NO_WRAP)
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString("data", encoded).apply()
    }
    fun clear(ctx: Context) { ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().remove("data").apply() }
}
