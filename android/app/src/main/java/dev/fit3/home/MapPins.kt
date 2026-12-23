package dev.fit3.home

import android.content.Context
import dev.fit3.home.map.DecodedMap
import org.json.JSONArray
import org.json.JSONObject
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Pins are bound to the map origin and sent with the map, never as an unbounded log. */
data class MapPin(val x: Int, val y: Int, val label: String)
class MapPins(context: Context) {
    private val prefs = context.getSharedPreferences("map-pins", Context.MODE_PRIVATE)
    private val ctx = context.applicationContext
    private fun key(map: DecodedMap): String {
        val bytes = runCatching { MapStore(ctx).mapFile.readBytes() }.getOrNull()
        if (bytes != null) {
            val library = MapLibrary(ctx)
            if (library.selectedMatches(bytes)) return "map:${library.selectedId}"
            return "bytes:" + java.security.MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it.toInt() and 255) }
        }
        return "${map.originLatE7},${map.originLonE7}"
    }
    fun get(map: DecodedMap): List<MapPin> = runCatching {
        val k = key(map)
        val migrated = ctx.getSharedPreferences("map-library", Context.MODE_PRIVATE).getBoolean("migrated", false)
        val legacy = if (!migrated) prefs.getString("${map.originLatE7},${map.originLonE7}", "[]") else "[]"
        val a = JSONArray(prefs.getString(k, legacy))
        (0 until minOf(a.length(), MAX)).map { a.getJSONObject(it) }.map { MapPin(it.getInt("x"), it.getInt("y"), it.getString("label")) }
    }.getOrDefault(emptyList())
    fun put(map: DecodedMap, pins: List<MapPin>) {
        require(pins.size <= MAX)
        val a = JSONArray(); pins.forEach { a.put(JSONObject().put("x", it.x).put("y", it.y).put("label", it.label)) }
        prefs.edit().putString(key(map), a.toString()).apply()
    }
    companion object {
        const val MAX = 16
        const val LABEL = 20
        const val PATH = "${MapSlots.DIR}/maprefs.bin"
        fun encode(map: DecodedMap, pins: List<MapPin>): ByteArray {
            require(pins.size <= MAX)
            val b = ByteBuffer.allocate(16 + MAX * 28).order(ByteOrder.LITTLE_ENDIAN)
            b.put("REF1".toByteArray(Charsets.US_ASCII)).putInt(map.originLatE7).putInt(map.originLonE7).putInt(pins.size)
            pins.forEach { p ->
                require(p.x in -1_000_000..1_000_000 && p.y in -1_000_000..1_000_000)    // metres from the origin; the band stores i32 (a scaled map reaches 262 km)
                val name = p.label.toByteArray(Charsets.US_ASCII)
                require(name.isNotEmpty() && name.size <= LABEL && p.label.all { it in ' '..'~' })
                b.putInt(p.x).putInt(p.y).put(name); repeat(LABEL - name.size) { b.put(0) }
            }
            return b.array()
        }
    }
}
