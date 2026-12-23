package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.provider.OpenableColumns
import android.view.View
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.TextView
import dev.fit3.home.map.*
import java.io.File
import java.util.Locale
import java.util.concurrent.CopyOnWriteArrayList

class MapSettingsInvalidException : IllegalStateException("Band Map settings are invalid")

/** What the Map tab remembers: the chosen GPX (copied into the app's files), its name, the corridor width, and the last built band file (map.bin) with its stats. */
class MapStore(private val ctx: Context) {
    companion object { private val configLock = Any() }
    private val prefs = ctx.getSharedPreferences("map-ui", Context.MODE_PRIVATE)
    val routeFile get() = File(ctx.filesDir, "route.gpx")
    val mapFile get() = File(ctx.filesDir, "map.bin")
    /** Complete companion-only source used to change layers without another download. */
    val layerSourceFile get() = File(ctx.filesDir, "map-layer-source.bin")
    private fun digest(bytes: ByteArray) = java.security.MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it.toInt() and 255) }
    fun hasLayerSource(): Boolean = layerSourceFile.isFile && layerSourceFile.length() <= MapFile.SOURCE_MAX_BYTES && mapFile.isFile &&
        runCatching { digest(mapFile.readBytes()) == prefs.getString("layer_map_digest", null) }.getOrDefault(false)
    fun invalidateLayerSource() { prefs.edit().remove("layer_map_digest").remove("layer_mask").commit(); layerSourceFile.delete() }
    var currentLayers: MapLayers
        get() { val mask = prefs.getInt("layer_mask", 63); return MapLayers((0..3).filter { mask and (1 shl it) != 0 }.toSet(), mask and 16 != 0, mask and 32 != 0) }
        private set(value) {
            val mask = value.roadClasses.fold(0) { a, c -> a or (1 shl c) } or (if (value.waterways) 16 else 0) or (if (value.waterAreas) 32 else 0)
            prefs.edit().putInt("layer_mask", mask).apply()
        }
    private fun writeAtomic(file: File, bytes: ByteArray) {
        val tmp = File(ctx.filesDir, file.name + ".tmp")
        tmp.writeBytes(bytes)
        if (!tmp.renameTo(file)) throw java.io.IOException("Could not save map")
    }
    fun saveLayerSource(bytes: ByteArray) {
        require(bytes.size <= MapFile.SOURCE_MAX_BYTES) { "Map exceeds the preview limit" }
        // Invalidate the association before replacing either file, so interruption cannot mix two maps.
        prefs.edit().remove("layer_map_digest").commit()
        writeAtomic(layerSourceFile, bytes); writeAtomic(mapFile, bytes)
        currentLayers = MapLayers()
        prefs.edit().putString("layer_map_digest", digest(bytes)).commit()
    }
    fun saveLayerSelection(built: BuiltMap, layers: MapLayers) {
        require(hasLayerSource()) { "Map has changed; download it again to choose layers" }
        prefs.edit().remove("layer_map_digest").commit()
        writeAtomic(mapFile, built.bytes)
        currentLayers = layers
        prefs.edit().putString("layer_map_digest", digest(built.bytes)).commit()
        overBudget = built.overBudget; dropped = emptyList(); droppedWater = false
    }
    var routeName: String; get() = prefs.getString("name", "") ?: ""; set(v) { prefs.edit().putString("name", v).apply() }
    /** Seconds the band's map screen stays on after the last touch; 0 = always on. */
    private fun mark(bit: Int) { prefs.edit().putInt("cfg_dirty", prefs.getInt("cfg_dirty", 0) or bit).apply() }
    var screenTimeoutS: Int; get() = prefs.getInt("screen_timeout_s", 0); set(v) = synchronized(configLock) { prefs.edit().putInt("screen_timeout_s", v).apply(); mark(MapConfigMerge.TIMEOUT) }
    var offlineSpeedTenths: Int; get() = prefs.getInt("offline_speed_tenths", MapCfg.DEFAULT_SPEED).coerceIn(1, MapCfg.MAX_SPEED); set(v) = synchronized(configLock) { prefs.edit().putInt("offline_speed_tenths", v.coerceIn(1, MapCfg.MAX_SPEED)).apply(); mark(MapConfigMerge.SPEED) }
    var offlineMode: Int; get() = prefs.getInt("offline_mode", MapCfg.MODE_TIME).coerceIn(MapCfg.MODE_TIME, MapCfg.MODE_STEPS); set(v) = synchronized(configLock) { prefs.edit().putInt("offline_mode", v.coerceIn(MapCfg.MODE_TIME, MapCfg.MODE_STEPS)).apply(); mark(MapConfigMerge.MODE) }
    var offlineStrideCm: Int; get() = prefs.getInt("offline_stride_cm", MapCfg.DEFAULT_STRIDE).coerceIn(MapCfg.MIN_STRIDE, MapCfg.MAX_STRIDE); set(v) = synchronized(configLock) { prefs.edit().putInt("offline_stride_cm", v.coerceIn(MapCfg.MIN_STRIDE, MapCfg.MAX_STRIDE)).apply(); mark(MapConfigMerge.STRIDE) }
    var musicRouteOnly: Boolean; get() = prefs.getBoolean("music_route_only", true); set(v) = synchronized(configLock) { prefs.edit().putBoolean("music_route_only", v).apply(); mark(MapConfigMerge.MUSIC) }
    var alertPct: Int; get() = prefs.getInt("alert_pct", MapCfg.DEFAULT_ALERT_PCT).coerceIn(0, MapCfg.MAX_ALERT_PCT); set(v) = synchronized(configLock) { prefs.edit().putInt("alert_pct", v.coerceIn(0, MapCfg.MAX_ALERT_PCT)).apply(); mark(MapConfigMerge.ALERT_PCT) }
    var alertS: Int; get() = prefs.getInt("alert_s", MapCfg.DEFAULT_ALERT_S).coerceIn(MapCfg.MIN_ALERT_S, MapCfg.MAX_ALERT_S); set(v) = synchronized(configLock) { prefs.edit().putInt("alert_s", v.coerceIn(MapCfg.MIN_ALERT_S, MapCfg.MAX_ALERT_S)).apply(); mark(MapConfigMerge.ALERT_S) }
    var alertVibrate: Boolean; get() = prefs.getBoolean("alert_vibrate", true); set(v) = synchronized(configLock) { prefs.edit().putBoolean("alert_vibrate", v).apply(); mark(MapConfigMerge.VIBRATE) }
    var repeatLaps: Boolean; get() = prefs.getBoolean("repeat_laps", true); set(v) = synchronized(configLock) { prefs.edit().putBoolean("repeat_laps", v).apply(); mark(MapConfigMerge.LAPS) }
    /** Step alerts every this many metres; 0 = every [alertPct] percent. */
    var alertM: Int; get() = prefs.getInt("alert_m", 0).let { if (it in MapCfg.MIN_ALERT_M..MapCfg.MAX_ALERT_M) it else 0 }; set(v) = synchronized(configLock) { prefs.edit().putInt("alert_m", if (v in MapCfg.MIN_ALERT_M..MapCfg.MAX_ALERT_M) v else 0).apply(); mark(MapConfigMerge.ALERT_M) }
    /** The band's Pace tab view, as last read from the band (band-owned: never marked dirty here). */
    private val paceView: Boolean get() = prefs.getBoolean("pace_view", false)
    fun config() = MapCfg(screenTimeoutS, offlineSpeedTenths, offlineMode, offlineStrideCm, musicRouteOnly, alertPct, alertS, alertVibrate, repeatLaps, alertM, paceView)
    private fun baseline(): MapCfg? = prefs.getString("cfg_baseline", null)?.let { runCatching { MapCfg.decode(android.util.Base64.decode(it, android.util.Base64.NO_WRAP)) }.getOrNull() }
    private fun saveConfig(value: MapCfg, baseline: MapCfg, dirty: Int) {
        prefs.edit().putInt("screen_timeout_s", value.screenTimeoutS).putInt("offline_speed_tenths", value.speedTenthsKmh)
            .putInt("offline_mode", value.offlineMode).putInt("offline_stride_cm", value.strideCm).putBoolean("music_route_only", value.musicRouteOnly)
            .putInt("alert_pct", value.alertPct).putInt("alert_s", value.alertS).putBoolean("alert_vibrate", value.vibrate).putBoolean("repeat_laps", value.repeatLaps)
            .putInt("alert_m", value.alertM).putBoolean("pace_view", value.paceView)
            .putString("cfg_baseline", android.util.Base64.encodeToString(baseline.encode(), android.util.Base64.NO_WRAP)).putInt("cfg_dirty", dirty).commit()
    }
    /** Read the shared file on demand. Dirty phone fields are retained until sent. */
    fun syncConfig(files: BandFiles, send: Boolean = false, preferPhone: Int = 0) {
        val raw = files.read(MapCfg.PATH, MapCfg.SIZE)
        val band = raw?.let { MapCfg.decode(it) ?: throw MapSettingsInvalidException() }
        val (phone, dirty, base) = synchronized(configLock) { Triple(config(), prefs.getInt("cfg_dirty", 0), baseline()) }
        val merged = if (band == null) phone else MapConfigMerge.merge(phone, band, base, dirty, if (send) preferPhone else MapConfigMerge.ALL)
        if (send && (band == null || merged != band)) MapSend.writeCfg(files, merged)
        // Preserve edits made while the band operation was in progress.
        synchronized(configLock) {
        val latest = config()
        val changed = (if (latest.screenTimeoutS != phone.screenTimeoutS) MapConfigMerge.TIMEOUT else 0) or
            (if (latest.speedTenthsKmh != phone.speedTenthsKmh) MapConfigMerge.SPEED else 0) or
            (if (latest.offlineMode != phone.offlineMode) MapConfigMerge.MODE else 0) or
            (if (latest.strideCm != phone.strideCm) MapConfigMerge.STRIDE else 0) or
            (if (latest.musicRouteOnly != phone.musicRouteOnly) MapConfigMerge.MUSIC else 0) or
            (if (latest.alertPct != phone.alertPct) MapConfigMerge.ALERT_PCT else 0) or
            (if (latest.alertS != phone.alertS) MapConfigMerge.ALERT_S else 0) or
            (if (latest.vibrate != phone.vibrate) MapConfigMerge.VIBRATE else 0) or
            (if (latest.repeatLaps != phone.repeatLaps) MapConfigMerge.LAPS else 0) or
            (if (latest.alertM != phone.alertM) MapConfigMerge.ALERT_M else 0)
        val applied = MapConfigMerge.merge(latest, merged, null, changed)
        val nextBase = if (send) merged else if (band == null) merged else MapConfigMerge.merge(base ?: band, band, null, dirty)
        saveConfig(applied, nextBase, (if (send) 0 else dirty) or changed)
        }
    }
    fun hasConfigEdits(): Boolean = synchronized(configLock) { prefs.getInt("cfg_dirty", 0) != 0 }
    fun discardConfigEdit(field: Int) = synchronized(configLock) { prefs.edit().putInt("cfg_dirty", prefs.getInt("cfg_dirty", 0) and field.inv()).commit() }
    /** Travel mode for a Google Maps link: 0 = as the link says, 1 walk, 2 bike, 3 car. */
    var widthM: Int; get() = prefs.getInt("corridorM", 300); set(v) { prefs.edit().putInt("corridorM", v).apply() }
    /** The width the saved map.bin was built with, or 0 when there is none for the current route. */
    var builtWidthM: Int; get() = prefs.getInt("built_width", 0); set(v) { prefs.edit().putInt("built_width", v).apply() }
    var dropped: List<Int>; get() = (prefs.getString("dropped", "") ?: "").split(',').mapNotNull { it.toIntOrNull() }; set(v) { prefs.edit().putString("dropped", v.joinToString(",")).apply() }
    var overBudget: Boolean; get() = prefs.getBoolean("over", false); set(v) { prefs.edit().putBoolean("over", v).apply() }
    var droppedWater: Boolean; get() = prefs.getBoolean("dropped_water", false); set(v) { prefs.edit().putBoolean("dropped_water", v).apply() }
    var includesWaterQuery: Boolean; get() = prefs.getBoolean("water_query", false); set(v) { prefs.edit().putBoolean("water_query", v).apply() }
    var includesWaterAreas: Boolean; get() = prefs.getBoolean("water_areas_query", false); set(v) { prefs.edit().putBoolean("water_areas_query", v).apply() }

    var areaMap: Boolean; get() = prefs.getBoolean("area_map", false); set(v) { prefs.edit().putBoolean("area_map", v).apply() }
    var bandAreaMap: Boolean; get() = prefs.getBoolean("band_area_map", false); set(v) { prefs.edit().putBoolean("band_area_map", v).apply() }

    fun saveRoute(gpx: String, name: String) {
        routeFile.writeText(gpx); routeName = name; clearMap()
    }
    fun clearMap() { mapFile.delete(); invalidateLayerSource(); builtWidthM = 0; dropped = emptyList(); overBudget = false; droppedWater = false; includesWaterQuery = false; includesWaterAreas = false }
    fun route(): List<LatLon>? = runCatching { GpxRoute.parse(routeFile.readText()) }.getOrNull()
}

/** The Map tab's background work (download+build, send), kept in the process so a rotation does not lose it. Listeners run on worker threads. */
object MapJob {
    enum class Phase { IDLE, DOWNLOADING, SENDING }
    @Volatile var phase = Phase.IDLE; private set
    /** Progress text while working; the last outcome (success or error) after. */
    @Volatile var message = ""; private set
    @Volatile var failed = false; private set
    /** The last send outcome, separate from the download's. */
    @Volatile var sendMessage = ""; private set
    @Volatile var sendFailed = false; private set
    /** The last "send the band settings" outcome (Settings screen). */
    @Volatile var cfgMessage = ""; private set
    @Volatile var cfgFailed = false; private set
    /** True only while the settings send (not the map send) is running. */
    @Volatile var cfgSending = false; private set
    @Volatile var cfgConflict = 0; private set
    @Volatile var cfgReadOnly = false; private set
    /** Count finished sends (map, settings): a screen compares it with the one it last showed to glow only on a new completion. */
    @Volatile var sendRevision = 0; private set
    @Volatile var cfgRevision = 0; private set
    @Volatile var slotNames: List<String?> = List(4) { null }; private set
    /** The slot names read by "Check band data" replace the ones kept in memory. */
    fun adoptSlotNames(names: List<String?>) { if (names.size == 4) slotNames = names }
    val listeners = CopyOnWriteArrayList<() -> Unit>()
    @Volatile private var cancel = false
    @Volatile private var fetcher: OverpassFetcher? = null

    private fun set(p: Phase, m: String, f: Boolean = false) { phase = p; message = m; failed = f; listeners.forEach { runCatching { it() } } }
    /** The revision is bumped last so a reader that sees it also sees the message and phase. */
    private fun setSend(p: Phase, m: String, f: Boolean = false) { sendMessage = m; sendFailed = f; phase = p; if (p == Phase.IDLE) sendRevision++; listeners.forEach { runCatching { it() } } }
    private fun setCfg(p: Phase, m: String, f: Boolean = false) { cfgMessage = m; cfgFailed = f; cfgSending = p == Phase.SENDING; phase = p; if (p == Phase.IDLE) cfgRevision++; listeners.forEach { runCatching { it() } } }
    private fun text(c: Context, id: Int, vararg a: Any) = c.getString(id, *a)

    @Synchronized fun download(ctx: Context, store: MapStore, route: List<LatLon>, widthM: Int) {
        if (phase != Phase.IDLE) return
        val app = ctx.applicationContext
        sendMessage = ""; sendFailed = false
        cancel = false; val f = HttpOverpassFetcher(); fetcher = f
        set(Phase.DOWNLOADING, text(app, R.string.map_working))
        Thread({
            try {
                val built = MapPipeline.run(route, widthM.toDouble(), f, cancelled = { cancel }, progress = { m -> if (phase == Phase.DOWNLOADING) set(Phase.DOWNLOADING, m) })
                store.saveLayerSource(built.bytes)
                store.areaMap = false; store.builtWidthM = widthM; store.dropped = built.droppedClasses; store.overBudget = built.overBudget; store.droppedWater = built.droppedWater; store.includesWaterQuery = true; store.includesWaterAreas = true
                set(Phase.IDLE, "")
            } catch (e: DownloadCancelled) { set(Phase.IDLE, text(app, R.string.map_cancelled))
            } catch (e: MapTooLargeException) { set(Phase.IDLE, text(app, R.string.map_too_large, e.message ?: ""), true)
            } catch (e: DownloadFailed) { set(Phase.IDLE, text(app, R.string.map_failed, e.message ?: ""), true)
            } catch (e: Exception) { set(Phase.IDLE, text(app, R.string.map_internal_error, "${e.javaClass.simpleName}: ${e.message}"), true) }
        }, "map-download").start()
    }

    @Synchronized fun downloadArea(ctx: Context, store: MapStore, bounds: MapBounds) {
        if (phase != Phase.IDLE) return
        val app = ctx.applicationContext
        sendMessage = ""; sendFailed = false
        cancel = false; val f = HttpOverpassFetcher(); fetcher = f
        set(Phase.DOWNLOADING, text(app, R.string.map_working))
        Thread({
            try {
                val built = MapPipeline.runArea(bounds, f, cancelled = { cancel }, progress = { m -> if (phase == Phase.DOWNLOADING) set(Phase.DOWNLOADING, m) })
                store.saveLayerSource(built.bytes)
                store.areaMap = true; store.builtWidthM = 0; store.dropped = built.droppedClasses; store.overBudget = built.overBudget; store.droppedWater = built.droppedWater; store.includesWaterQuery = true; store.includesWaterAreas = true
                set(Phase.IDLE, "")
            } catch (e: DownloadCancelled) { set(Phase.IDLE, text(app, R.string.map_cancelled))
            } catch (e: Exception) { set(Phase.IDLE, text(app, R.string.map_failed, e.message ?: ""), true) }
        }, "map-area-download").start()
    }

    fun cancelDownload() { cancel = true; fetcher?.cancel() }

    /** Build the existing band format from the imported route without querying a map server. */
    @Synchronized fun routeOnly(ctx: Context, store: MapStore, route: List<LatLon>, widthM: Int) {
        if (phase != Phase.IDLE) return
        val app = ctx.applicationContext
        cancel = false; fetcher = null
        set(Phase.DOWNLOADING, "Preparing route…")
        Thread({
            try {
                val built = MapBuilder.build(route, emptyList(), widthM.toDouble())
                if (cancel) throw DownloadCancelled()
                store.saveLayerSource(built.bytes)
                store.areaMap = false; store.builtWidthM = widthM; store.dropped = emptyList()
                store.overBudget = built.overBudget; store.droppedWater = false
                store.includesWaterQuery = true; store.includesWaterAreas = true
                set(Phase.IDLE, "")
            } catch (e: DownloadCancelled) { set(Phase.IDLE, text(app, R.string.map_cancelled))
            } catch (e: Exception) { set(Phase.IDLE, "Could not prepare route: ${e.message}", true) }
        }, "map-route-only").start()
    }

    /** Apply an explicit selection to the current working map, retaining the original source. */
    @Synchronized fun applyLayers(ctx: Context, store: MapStore, layers: MapLayers) {
        if (phase != Phase.IDLE) return
        val app = ctx.applicationContext
        cancel = false; fetcher = null
        set(Phase.DOWNLOADING, "Applying map layers…")
        Thread({
            try {
                if (!store.hasLayerSource()) throw IllegalStateException("Map has changed; download it again to choose layers")
                val pins = MapPins(app)
                val oldPins = pins.get(MapFile.decode(store.mapFile.readBytes()))
                val built = MapFile.filter(store.layerSourceFile.readBytes(), layers)
                if (cancel) throw DownloadCancelled()
                store.saveLayerSelection(built, layers)
                pins.put(MapFile.decode(built.bytes), oldPins)
                set(Phase.IDLE, "")
            } catch (e: DownloadCancelled) { set(Phase.IDLE, text(app, R.string.map_cancelled))
            } catch (e: Exception) { set(Phase.IDLE, "Could not apply map layers: ${e.message}", true) }
        }, "map-layers").start()
    }

    /** Writes only the map app's settings (the Map tab's own button). */
    @Synchronized fun sendConfig(ctx: Context, readOnly: Boolean = false, preferPhone: Int = 0) {
        if (phase != Phase.IDLE) return
        val app = ctx.applicationContext
        cfgConflict = 0; cfgReadOnly = readOnly
        setCfg(Phase.SENDING, if (readOnly) "Checking band settings…" else text(app, R.string.map_sending))
        Thread({
            try {
                BandLink.use(app, who = "Map settings sync") { MapStore(app).syncConfig(it, send = !readOnly, preferPhone = preferPhone) }
                setCfg(Phase.IDLE, if (readOnly) "Band settings checked" else text(app, R.string.map_cfg_sent))
            } catch (e: MapConfigMerge.Conflict) {
                cfgConflict = e.field
                setCfg(Phase.IDLE, "A setting changed on both devices", true)
            } catch (e: Exception) {
                // A write that stopped part-way leaves the slot files and the index in an unknown mix: the slot names shown are in doubt until the index is read again.
                if (e is BandFiles.BandException && e !is LinkException && e !is BandFiles.WriteNotStarted) DesyncStore.flag(app, BandSection.MAPS, "a map send stopped part-way: ${e.message}")
                val s = SyncErrors.classify(e)
                val shown = if (s.error == null || s.error == SyncError.BAND_ERROR || s.error == SyncError.BAND_BUSY) s.message else app.getString(app.resources.getIdentifier("err_${s.error.name}", "string", app.packageName))
                setCfg(Phase.IDLE, text(app, R.string.map_send_failed, shown), true)
            }
        }, "map-cfg").start()
    }

    /** Writes the map file ([MapSend.PATH]) through the same BandLink/BandFiles path as the to-do sync, then reads it back. */
    @Synchronized fun send(ctx: Context, data: ByteArray, slot: Int = 0, name: String = "Map") {
        if (phase != Phase.IDLE) return
        require(slot in 0..3 && name.isNotBlank() && name.length <= MapSlots.NAME_BYTES && name.all { it in ' '..'~' })
        val app = ctx.applicationContext
        setSend(Phase.SENDING, text(app, R.string.map_sending))
        Thread({
            try {
                val map = MapFile.decode(data)
                val refs = MapPins.encode(map, MapPins(app).get(map))
                if (PosFeedJob.running) throw BandFiles.WriteNotStarted("Stop live position before sending a map.")
                BandLink.use(app, who = "Map send") { files ->
                    MapStore(app).syncConfig(files, send = true)
                    val slots = MapSend.replaceSlot(files, MapSend.index(files, app), slot, data, refs, name, null, BandLink::reportProgress)
                    slotNames = slots.map { it?.name }
                }
                MapStore(app).bandAreaMap = map.route.isEmpty()
                setSend(Phase.IDLE, text(app, R.string.map_sent, data.size))
            } catch (e: Exception) {
                if (e is BandFiles.BandException && e !is LinkException && e !is BandFiles.WriteNotStarted) DesyncStore.flag(app, BandSection.MAPS, "a map send stopped part-way: ${e.message}")
                val s = SyncErrors.classify(e)
                val shown = if (s.error == null || s.error == SyncError.BAND_ERROR || s.error == SyncError.BAND_BUSY) s.message else app.getString(app.resources.getIdentifier("err_${s.error.name}", "string", app.packageName))
                setSend(Phase.IDLE, text(app, R.string.map_send_failed, shown), true)
            }
        }, "map-send").start()
    }

    /** Query the band rather than presenting stale names when choosing a slot. */
    @Synchronized fun refreshSlotNames(ctx: Context, done: (List<String?>, String?, Boolean) -> Unit) {
        if (phase != Phase.IDLE || PosFeedJob.running) { done(slotNames, "Stop live position or wait for the current task.", false); return }
        val app = ctx.applicationContext
        set(Phase.SENDING, text(app, R.string.map_sending))
        Thread({
            try {
                val names = BandLink.use(app, who = "Map slots") { MapSend.index(it, app, BandLink::reportProgress).map { entry -> entry?.name } }
                slotNames = names; DesyncStore.clear(app, BandSection.MAPS); set(Phase.IDLE, ""); done(names, null, false)
            } catch (e: Exception) { set(Phase.IDLE, ""); done(slotNames, e.message ?: "Could not read band map slots", e is MapIndexUnreadable) }
        }, "map-slots").start()
    }

    /** User-confirmed recovery after [MapIndexUnreadable]: rebuilds the band's index from its slot files. */
    @Synchronized fun recreateIndex(ctx: Context, done: (List<String?>, String?) -> Unit) {
        if (phase != Phase.IDLE || PosFeedJob.running) { done(slotNames, "Stop live position or wait for the current task."); return }
        val app = ctx.applicationContext
        set(Phase.SENDING, text(app, R.string.map_sending))
        Thread({
            try {
                val names = BandLink.use(app, who = "Map index recovery") { files ->
                    val entries = MapSend.rebuildIndex(files, BandLink::reportProgress)
                    val prefs = app.getSharedPreferences("map-slots-protocol", Context.MODE_PRIVATE)
                    if (!prefs.edit().putBoolean("initialized", true).remove("pending_index").commit()) throw BandFiles.BandException("Could not save map index state")
                    entries.map { it?.name }
                }
                slotNames = names; DesyncStore.clear(app, BandSection.MAPS); set(Phase.IDLE, ""); done(names, null)
            } catch (e: Exception) { set(Phase.IDLE, ""); done(slotNames, e.message ?: "Could not recreate the band map index") }
        }, "map-index-recover").start()
    }
}

/** The band's map index (or the files it describes) cannot be trusted: the user may retry or recreate it from the band's files. */
class MapIndexUnreadable(message: String) : BandFiles.BandException(message)

/** The band write for the map file; split out so it can be tested with a mock band. */
object MapSend {
    const val PATH = "${MapSlots.DIR}/map.bin"
    private const val PREFS = "map-slots-protocol"
    private fun checked(files: BandFiles, path: String, data: ByteArray, limit: Int, progress: (Int) -> Unit = {}) {
        files.write(path, data) { done, _ -> progress(done) }
        if (files.read(path, limit) { done, _ -> progress(data.size + done) }?.contentEquals(data) != true) throw BandFiles.BandException("Band read-back failed for $path")
    }
    fun ensureGuard(files: BandFiles) {
        val guard = files.read(MapSlots.GUARD_PATH, MapSlots.GUARD.size)
        if (guard == null) checked(files, MapSlots.GUARD_PATH, MapSlots.GUARD, MapSlots.GUARD.size)
        else if (!guard.contentEquals(MapSlots.GUARD)) throw MapIndexUnreadable("Band map guard is invalid; recovery is required.")
    }
    fun writeIndex(files: BandFiles, slots: List<MapSlots.Entry?>) = checked(files, MapSlots.PATH, MapSlots.encode(slots), MapSlots.SIZE)
    fun writeSlot(files: BandFiles, slot: Int, data: ByteArray, refs: ByteArray) {
        require(slot in 0..3 && data.size in 1..MapFile.BUDGET_BYTES && refs.size == 464)
        checked(files, MapSlots.maps[slot], data, MapFile.BUDGET_BYTES)
        checked(files, MapSlots.refs[slot], refs, 464)
    }
    /** Publish only after both payloads have been read back. Failure leaves the slot unavailable. */
    fun replaceSlot(files: BandFiles, original: List<MapSlots.Entry?>, slot: Int, data: ByteArray, refs: ByteArray, name: String, cfg: MapCfg? = null, progress: (Int) -> Unit = {}): List<MapSlots.Entry?> {
        require(slot in 0..3 && original.size == 4 && data.size in 1..MapFile.BUDGET_BYTES && refs.size == 464)
        val next = original.toMutableList(); next[slot] = null
        MapSlots.encode(next) // validate the input before invalidating the existing entry
        val published = MapSlots.Entry(MapSlots.crc(data), data.size, MapSlots.crc(refs), name)
        MapSlots.encode(next.toMutableList().apply { this[slot] = published })
        val config = cfg?.encode()
        val total = 2 * (2 * MapSlots.SIZE + data.size + refs.size + (config?.size ?: 0))
        var completed = 0
        fun transfer(path: String, bytes: ByteArray, limit: Int) {
            checked(files, path, bytes, limit) { n -> progress(((completed + n).toLong() * 100 / total).toInt().coerceAtMost(99)) }
            completed += 2 * bytes.size
        }
        progress(0)
        transfer(MapSlots.PATH, MapSlots.encode(next), MapSlots.SIZE)
        transfer(MapSlots.maps[slot], data, MapFile.BUDGET_BYTES)
        transfer(MapSlots.refs[slot], refs, 464)
        if (config != null) transfer(MapCfg.PATH, config, 1 shl 20)
        next[slot] = published
        transfer(MapSlots.PATH, MapSlots.encode(next), MapSlots.SIZE)
        progress(100)
        return next
    }
    /** Migrate legacy data only if no secondary slot has ever been observed. File-open errors are generic. */
    fun index(files: BandFiles, ctx: Context, progress: (Int) -> Unit = {}): List<MapSlots.Entry?> {
        val prefs = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        progress(0)
        val raw = files.read(MapSlots.PATH, MapSlots.SIZE) { done, total -> if (total > 0) progress((done.toLong() * 40 / total).toInt()) }
        progress(40)
        val pendingText = prefs.getString("pending_index", null)
        if (pendingText != null) {
            val pending = try { android.util.Base64.decode(pendingText, android.util.Base64.NO_WRAP) } catch (e: Exception) { throw MapIndexUnreadable("Pending band map migration is invalid; recovery is required.") }
            val expected = try { MapSlots.decode(pending) } catch (e: Exception) { throw MapIndexUnreadable("Pending band map migration is invalid; recovery is required.") }
            if (raw != null && !raw.contentEquals(pending) && runCatching { MapSlots.decode(raw) }.isSuccess)
                throw MapIndexUnreadable("Band map index changed during migration; recovery is required.")
            ensureGuard(files); progress(70)
            if (raw == null || !raw.contentEquals(pending)) {
                val maps = MapSlots.maps.map { files.read(it, MapFile.BUDGET_BYTES) }
                val refs = MapSlots.refs.map { files.read(it, 464) }
                if (!MapSlots.matchesPending(expected, maps, refs)) throw MapIndexUnreadable("Band map files changed during migration; not replacing the index.")
                writeIndex(files, expected)
            }
            if (!prefs.edit().putBoolean("initialized", true).remove("pending_index").commit()) throw BandFiles.BandException("Could not finish map migration state")
            return expected
        }
        if (raw != null) {
            val decoded = try { MapSlots.decode(raw) } catch (e: IllegalArgumentException) { throw MapIndexUnreadable("Band map index is invalid; not replacing it.") }
            ensureGuard(files); progress(90)
            prefs.edit().putBoolean("initialized", true).commit()
            return decoded
        }
        if (prefs.getBoolean("initialized", false)) {
            // A reset band has none of the map files. Anything present means the index merely failed to read: keep refusing.
            val blank = files.read(MapSlots.GUARD_PATH, MapSlots.GUARD.size) == null &&
                MapSlots.maps.all { files.read(it, MapFile.BUDGET_BYTES) == null } && MapSlots.refs.all { files.read(it, 464) == null }
            if (!blank) throw MapIndexUnreadable("Band map index could not be read; not replacing it.")
            if (!prefs.edit().remove("initialized").commit()) throw BandFiles.BandException("Could not reset map migration state")
        }
        if (files.read(MapSlots.GUARD_PATH, MapSlots.GUARD.size) != null) throw MapIndexUnreadable("Band map index is unavailable but multi-map storage exists; recovery is required.")
        for (i in 1..3) if (files.read(MapSlots.maps[i], MapFile.BUDGET_BYTES) != null || files.read(MapSlots.refs[i], 464) != null)
            throw MapIndexUnreadable("Band map index is unavailable but slot data exists; recovery is required.")
        progress(70)
        val legacy = files.read(MapSlots.maps[0], MapFile.BUDGET_BYTES)
        val legacyRefs = files.read(MapSlots.refs[0], 464)
        if (legacy == null && legacyRefs != null) throw MapIndexUnreadable("Legacy map could not be read; not replacing the index.")
        val first = if (legacy == null) null else {
            if (legacyRefs == null || legacyRefs.size != 464) throw MapIndexUnreadable("Legacy map pins could not be read; not replacing the index.")
            try { MapFile.decode(legacy) } catch (e: Exception) { throw MapIndexUnreadable("Legacy map is invalid; not replacing the index.") }
            MapSlots.Entry(MapSlots.crc(legacy), legacy.size, MapSlots.crc(legacyRefs), "Map")
        }
        val result = listOf(first, null, null, null)
        val pending = android.util.Base64.encodeToString(MapSlots.encode(result), android.util.Base64.NO_WRAP)
        if (!prefs.edit().putBoolean("initialized", true).putString("pending_index", pending).commit()) throw BandFiles.BandException("Could not save map migration state")
        ensureGuard(files)
        writeIndex(files, result)
        if (!prefs.edit().remove("pending_index").commit()) throw BandFiles.BandException("Could not finish map migration state")
        return result
    }
    /** Forced recovery: trust the band's own slot files, not the index. A slot whose map decodes and whose pins are 464 bytes is kept (named "Map N"); anything else becomes empty. */
    fun rebuildIndex(files: BandFiles, progress: (Int) -> Unit = {}): List<MapSlots.Entry?> {
        progress(0)
        val entries = MapSlots.maps.indices.map { i ->
            val map = files.read(MapSlots.maps[i], MapFile.BUDGET_BYTES)
            val refs = files.read(MapSlots.refs[i], 464)
            progress(10 + 15 * (i + 1))
            if (map == null || refs == null || refs.size != 464 || runCatching { MapFile.decode(map) }.isFailure) null
            else MapSlots.Entry(MapSlots.crc(map), map.size, MapSlots.crc(refs), "Map ${i + 1}")
        }
        checked(files, MapSlots.GUARD_PATH, MapSlots.GUARD, MapSlots.GUARD.size)
        writeIndex(files, entries)
        progress(100)
        return entries
    }
    fun write(files: BandFiles, data: ByteArray) {
        files.write(PATH, data)
        if (files.read(PATH)?.contentEquals(data) != true) throw BandFiles.BandException("The band's copy differs from what was sent; try again.")
    }
    fun writeRefs(files: BandFiles, data: ByteArray) {
        files.write(MapPins.PATH, data)
        if (files.read(MapPins.PATH)?.contentEquals(data) != true) throw BandFiles.BandException("The band's pin copy differs; try again.")
    }
    fun writeCfg(files: BandFiles, cfg: MapCfg, progress: (Int) -> Unit = {}) {
        val b = cfg.encode()
        files.write(MapCfg.PATH, b) { sent, _ -> progress(sent * 50 / b.size) }
        if (files.read(MapCfg.PATH, 1 shl 20) { done, _ -> progress(50 + minOf(done, b.size) * 49 / b.size) }?.contentEquals(b) != true) throw BandFiles.BandException("The band's copy differs from what was sent; try again.")
    }
}

