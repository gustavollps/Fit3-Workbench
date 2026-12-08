package dev.fit3.home

import android.content.Context
import android.util.Base64
import org.json.JSONArray
import org.json.JSONObject

/** Journal the next snapshot before transfer, so an interrupted acknowledgement is recoverable. */
class PrefsSyncState(context: Context) : SyncStateStore {
    private val prefs = context.getSharedPreferences("todo-sync", Context.MODE_PRIVATE)
    private fun encode(state: SyncState): JSONObject {
        require(state.ids.size == state.done.size)
        return JSONObject().put("snapshot", state.snapshot).put("ids", JSONArray(state.ids)).put("done", JSONArray(state.done))
    }
    private fun decode(json: JSONObject): SyncState {
        val ids = json.getJSONArray("ids"); val done = json.getJSONArray("done")
        require(ids.length() == done.length())
        return SyncState(json.getLong("snapshot"), (0 until ids.length()).map { ids.getString(it) }, (0 until done.length()).map { done.getBoolean(it) })
    }
    private fun damaged(): Nothing = throw SourceException("Saved sync state is damaged; the band's changes were not overwritten.")
    override fun load(): SyncState? {
        val raw = prefs.getString("state", null) ?: return null
        return try { decode(JSONObject(raw)) } catch (_: Exception) { damaged() }
    }
    override fun pending(): PendingSync? {
        val raw = prefs.getString("pending", null) ?: return null
        return try {
            val json = JSONObject(raw)
            PendingSync(decode(json.getJSONObject("state")), Base64.decode(json.getString("hash"), Base64.NO_WRAP))
        } catch (_: Exception) { damaged() }
    }
    override fun prepare(pending: PendingSync) {
        val json = JSONObject().put("state", encode(pending.state)).put("hash", Base64.encodeToString(pending.hash, Base64.NO_WRAP))
        check(prefs.edit().putString("pending", json.toString()).commit()) { "Could not save pending sync state" }
    }
    override fun promote() {
        val next = pending() ?: throw IllegalStateException("No pending sync")
        check(prefs.edit().putString("state", encode(next.state).toString()).remove("pending").commit()) { "Could not save sync state" }
    }
    override fun discardPending() {
        check(prefs.edit().remove("pending").commit()) { "Could not clear pending sync state" }
    }
}
