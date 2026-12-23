package dev.fit3.home

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

/** The last completed read of all hub slots. A missing cache means unknown, not an empty band. */
object BandAppsCache {
    data class Snapshot(val table: List<BandInstall.Slot?>, val at: Long)
    private const val PREFS = "bandapps_snapshot"
    private val hash = Regex("[0-9a-f]{64}")

    fun encode(snapshot: Snapshot): String {
        require(snapshot.table.size == BandInstall.SLOTS && snapshot.at > 0)
        val slots = JSONArray()
        snapshot.table.forEach { s ->
            if (s == null) slots.put(JSONObject.NULL)
            else {
                require(s.size in 0..BandInstall.READ_LIMIT && (s.sha256 == null || hash.matches(s.sha256)))
                val o = JSONObject().put("size", s.size)
                s.name?.let { o.put("name", it) }
                s.sha256?.let { o.put("sha256", it) }
                s.version?.let { o.put("version", it) }
                slots.put(o)
            }
        }
        return JSONObject().put("at", snapshot.at).put("slots", slots).toString()
    }

    fun decode(text: String?): Snapshot? = runCatching {
        val root = JSONObject(text ?: return null)
        val at = root.getLong("at").also { require(it > 0) }
        val slots = root.getJSONArray("slots")
        require(slots.length() == BandInstall.SLOTS)
        val table = (0 until slots.length()).map { i ->
            if (slots.isNull(i)) null else {
                val o = slots.getJSONObject(i)
                val name = if (o.has("name")) o.getString("name").also { require(it.isNotEmpty()) } else null
                val size = o.getInt("size").also { require(it in 0..BandInstall.READ_LIMIT) }
                val sha = if (o.has("sha256")) o.getString("sha256").also { require(hash.matches(it)) } else null
                val version = if (o.has("version")) o.getString("version").also { require(it.isNotEmpty()) } else null
                BandInstall.Slot(name, size, sha, version)
            }
        }
        Snapshot(table, at)
    }.getOrNull()

    fun load(ctx: Context): Snapshot? = decode(ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString("snapshot", null))

    fun save(ctx: Context, table: List<BandInstall.Slot?>, at: Long) {
        val snapshot = encode(Snapshot(table, at))
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString("snapshot", snapshot).apply()
    }
}
