package dev.fit3.home

import android.content.Context
import android.util.Base64
import dev.fit3.home.map.GpxRoute
import dev.fit3.home.map.LatLon
import dev.fit3.home.map.MapFile
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.UUID

/** Files are individual bounded library records; a failed update leaves the prior record intact. */
internal class MapLibraryDisk(private val root: File) {
    fun path(id: String): File { require(id.matches(Regex("[a-f0-9-]{36}"))); return File(root, "$id.json") }
    fun files(): List<File> = root.listFiles()?.filter { it.name.matches(Regex("[a-f0-9-]{36}\\.json")) }?.sortedBy { it.name } ?: emptyList()
    fun read(file: File): JSONObject = JSONObject(file.readText(Charsets.UTF_8))
    fun write(id: String, value: JSONObject) {
        root.mkdirs()
        val dest = path(id); val tmp = File(root, "$id.tmp")
        tmp.outputStream().use { it.write(value.toString().toByteArray(Charsets.UTF_8)); it.fd.sync() }
        if (!tmp.renameTo(dest)) { tmp.delete(); throw java.io.IOException("Could not save map") }
    }
    fun create(value: JSONObject): String {
        require(files().size < MapLibrary.LIMIT) { "The library already contains 20 maps. Delete one first." }
        val id = UUID.randomUUID().toString(); write(id, value); return id
    }
}

/** A bounded collection of independent snapshots; the old files remain the editable working copy. */
class MapLibrary(private val context: Context) {
    data class Entry(val id: String, val name: String)
    private val root = File(context.filesDir, "map-library")
    private val disk = MapLibraryDisk(root)
    private val prefs = context.getSharedPreferences("map-library", Context.MODE_PRIVATE)
    private val store get() = MapStore(context)
    private fun path(id: String) = disk.path(id)
    private fun read(file: File) = disk.read(file)
    private fun write(id: String, value: JSONObject) = disk.write(id, value)
    private fun listFiles() = disk.files()
    fun entries(): List<Entry> = listFiles().map { f ->
        val id = f.name.removeSuffix(".json")
        Entry(id, runCatching { read(f).getString("name") }.getOrDefault("Unreadable map ${id.take(4)}"))
    }
    val selectedId: String? get() = prefs.getString("selected", null)
    fun selected(): Entry? = entries().firstOrNull { it.id == selectedId }
    /** Decode a saved snapshot without replacing the editable working map. */
    fun preview(id: String): dev.fit3.home.map.DecodedMap {
        val bytes = Base64.decode(read(path(id)).getString("map"), Base64.DEFAULT)
        require(bytes.size <= MapFile.BUDGET_BYTES) { "Map exceeds the size limit" }
        return MapFile.decode(bytes)
    }
    fun selectedMatches(bytes: ByteArray): Boolean = selectedId?.let { id -> runCatching { Base64.decode(read(path(id)).getString("map"), Base64.DEFAULT).contentEquals(bytes) }.getOrDefault(false) } ?: false

    /** Migrate by copying, never consuming the existing map or its pins. */
    @Synchronized fun migrate() {
        if (prefs.getBoolean("migrated", false)) return
        if (entries().isEmpty() && store.mapFile.exists()) {
            val oldName = store.routeName.ifBlank { if (store.areaMap) "Area map" else "My map" }
            val ascii = java.text.Normalizer.normalize(oldName, java.text.Normalizer.Form.NFD)
                .filter { it in ' '..'~' }.trim().take(20).ifBlank { "My map" }
            saveCurrent(ascii)
        }
        prefs.edit().putBoolean("migrated", true).commit()
    }
    @Synchronized fun saveCurrent(name: String): Entry {
        require(entries().size < LIMIT) { "The library already contains 20 maps. Delete one first." }
        val title = validName(name)
        val s = store
        val bytes = s.mapFile.readBytes()
        require(bytes.size <= MapFile.BUDGET_BYTES) { "Map exceeds the size limit" }
        val map = MapFile.decode(bytes)
        val savedPins = MapPins(context).get(map)
        val pins = JSONArray()
        savedPins.forEach { pins.put(JSONObject().put("x", it.x).put("y", it.y).put("label", it.label)) }
        val obj = JSONObject().put("name", title).put("map", Base64.encodeToString(bytes, Base64.NO_WRAP))
            .put("route", if (s.routeFile.exists()) s.routeFile.readText(Charsets.UTF_8) else "")
            .put("routeName", s.routeName).put("width", s.widthM).put("builtWidth", s.builtWidthM)
            .put("dropped", JSONArray(s.dropped)).put("over", s.overBudget).put("droppedWater", s.droppedWater)
            .put("water", s.includesWaterQuery).put("areas", s.includesWaterAreas).put("area", s.areaMap).put("pins", pins)
        val id = disk.create(obj)
        prefs.edit().putString("selected", id).commit()
        MapPins(context).put(map, savedPins)
        return Entry(id, title)
    }
    @Synchronized fun open(id: String) {
        val obj = read(path(id)); val bytes = Base64.decode(obj.getString("map"), Base64.DEFAULT)
        require(bytes.size <= MapFile.BUDGET_BYTES); val map = MapFile.decode(bytes)
        val s = store
        s.invalidateLayerSource()
        val tmp = File(context.filesDir, "library-map.tmp"); tmp.writeBytes(bytes)
        if (!tmp.renameTo(s.mapFile)) throw java.io.IOException("Could not open map")
        val route = obj.optString("route", "")
        if (route.isEmpty()) s.routeFile.delete() else { val r = File(context.filesDir, "library-route.tmp"); r.writeText(route); if (!r.renameTo(s.routeFile)) throw java.io.IOException("Could not open route") }
        s.routeName = obj.optString("routeName", ""); s.widthM = obj.optInt("width", 300); s.builtWidthM = obj.optInt("builtWidth", 0)
        val dropped = obj.optJSONArray("dropped") ?: JSONArray(); s.dropped = (0 until dropped.length()).map { dropped.getInt(it) }
        s.overBudget = obj.optBoolean("over"); s.droppedWater = obj.optBoolean("droppedWater"); s.includesWaterQuery = obj.optBoolean("water"); s.includesWaterAreas = obj.optBoolean("areas"); s.areaMap = obj.optBoolean("area")
        prefs.edit().putString("selected", id).commit()
        val pins = obj.optJSONArray("pins") ?: JSONArray()
        MapPins(context).put(map, (0 until pins.length()).map { val p = pins.getJSONObject(it); MapPin(p.getInt("x"), p.getInt("y"), p.getString("label")) })
    }
    @Synchronized fun updatePins(pins: List<MapPin>) {
        val id = selectedId ?: return
        val obj = runCatching { read(path(id)) }.getOrNull() ?: return
        val saved = Base64.decode(obj.getString("map"), Base64.DEFAULT)
        if (!store.mapFile.exists() || !store.mapFile.readBytes().contentEquals(saved)) return
        val a = JSONArray(); pins.forEach { a.put(JSONObject().put("x", it.x).put("y", it.y).put("label", it.label)) }
        obj.put("pins", a); write(id, obj)
    }
    @Synchronized fun rename(id: String, name: String) { val obj = read(path(id)); obj.put("name", validName(name)); write(id, obj) }
    @Synchronized fun delete(id: String) { if (!path(id).delete()) throw java.io.IOException("Could not delete map"); if (selectedId == id) prefs.edit().remove("selected").commit() }
    /** The saved map whose file has this CRC32 (the band's map identity), with its route if it has one; null when the phone holds no such map. */
    fun findByCrc(crc: Long): dev.fit3.home.KnownMap? {
        for (f in listFiles()) {
            val found = runCatching {
                val obj = read(f); val bytes = Base64.decode(obj.getString("map"), Base64.DEFAULT)
                if (MapSlots.crc(bytes) != crc) null else {
                    val map = MapFile.decode(bytes)
                    dev.fit3.home.KnownMap(LatLon(map.originLatE7 / 1e7, map.originLonE7 / 1e7), obj.optString("route").takeIf { it.isNotEmpty() && map.routePointCount >= 2 }?.let { GpxRoute.parse(it) }, map.scaleM)
                }
            }.getOrNull()
            if (found != null) return found
        }
        return null
    }
    fun findRoute(bytes: ByteArray): List<LatLon>? {
        if (runCatching { MapFile.decode(bytes).routePointCount < 2 }.getOrDefault(true)) return null
        for (f in listFiles()) {
            val route = runCatching {
                val obj = read(f)
                if (!Base64.decode(obj.getString("map"), Base64.DEFAULT).contentEquals(bytes)) null
                else obj.optString("route").takeIf { it.isNotEmpty() }?.let { GpxRoute.parse(it) }
            }.getOrNull()
            if (route != null) return route
        }
        return null
    }
    companion object {
        const val LIMIT = 20
        fun validName(name: String): String = name.trim().also { require(it.isNotEmpty() && it.length <= 20 && it.all { c -> c in ' '..'~' }) { "Use 1–20 basic Latin characters for the map name." } }
    }
}
