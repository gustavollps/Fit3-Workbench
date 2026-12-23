package dev.fit3.home

import android.content.Context
import android.content.pm.PackageManager
import android.os.Handler
import android.os.Looper
import org.json.JSONArray
import org.json.JSONObject
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicBoolean

/** Counts the times the phone's stored copies of the band's data were replaced by a check; a screen that holds a copy in memory reloads it when the count moved. */
object BandCaches { @Volatile var revision = 0 }

/** [BandDataCheck.Caches] over the app's own storage: the same preference files and files the screens read and write. */
class AndroidBandCaches(context: Context) : BandDataCheck.Caches {
    private val ctx = context.applicationContext
    private val main = Handler(Looper.getMainLooper())
    private val appsPrefs = ctx.getSharedPreferences("bandapps", Context.MODE_PRIVATE)
    private val tilesPrefs = ctx.getSharedPreferences("tiles", Context.MODE_PRIVATE)
    private val shortcutsPrefs = ctx.getSharedPreferences("shortcuts", Context.MODE_PRIVATE)

    override fun apps() = BandAppsCache.load(ctx)?.table
    override fun appOrder(): List<String>? = runCatching { appsPrefs.getString("order", null)?.let { s -> JSONArray(s).let { a -> List(a.length()) { a.getString(it) } } } }.getOrNull()
    override fun appOrderDirty() = appsPrefs.getBoolean("orderDirty", false)
    override fun saveApps(table: List<BandInstall.Slot?>, order: List<String>?) {
        BandAppsCache.save(ctx, table, System.currentTimeMillis())
        val names = JSONArray().also { a -> table.forEach { a.put(it?.name ?: JSONObject.NULL) } }.toString()
        // The Tiles and Shortcuts screens keep the installed names beside their selection.
        tilesPrefs.edit().putString("names", names).apply(); shortcutsPrefs.edit().putString("names", names).apply()
        if (order != null) appsPrefs.edit().putString("order", JSONArray(order).toString()).putBoolean("orderDirty", false).apply()
        main.post { BandUiJobs.appTable = table }      // BandUiJobs is a main-thread registry
    }

    override fun tiles() = TilesModel.decodeSaved(tilesPrefs.getString("selection", null))
    override fun tilesDirty() = tilesPrefs.getBoolean("dirty", false)
    override fun saveTiles(selection: List<Int>) { tilesPrefs.edit().putString("selection", TilesModel.encodeSaved(selection)).apply() }
    override fun shortcuts() = ShortcutsModel.decodeSaved(shortcutsPrefs.getString("selection", null))
    override fun shortcutsDirty() = shortcutsPrefs.getBoolean("dirty", false)
    override fun saveShortcuts(cells: List<Int>) { shortcutsPrefs.edit().putString("selection", ShortcutsModel.encodeSaved(cells)).apply() }

    override fun music() = MusicBandCache.load(ctx)
    override fun saveMusic(slots: List<MusicBand.Slot>) = MusicBandCache.save(ctx, MusicBandCache.adopt(music(), slots, System.currentTimeMillis(), BandMigration.notice(ctx, BandMigration.MUSIC.app)))
    override fun playlistsRead(lists: List<MusicPlaylists.ListEntry>?) { if (lists == null) MusicPlaylistCache.clear(ctx) else MusicPlaylistCache.save(ctx, lists) }

    /** The names in memory are all empty until a read: that reads as "no earlier copy", not as an empty band. */
    override fun mapNames() = MapJob.slotNames.takeIf { n -> n.any { it != null } }
    override fun saveMapNames(names: List<String?>) = MapJob.adoptSlotNames(names)

    override fun faceId() = BandFace.cachedId(ctx)
    override fun refreshFace(files: BandFiles) = BandFace.refresh(ctx, files, reuseUnchanged = false)

    override fun libRecords() = BandLibs.store(ctx).all()
    override fun dropLib(id: String) = BandLibs.store(ctx).remove(id)
}

/**
 * Runs [BandDataCheck] on its own thread (never on [Execution.worker], so it cannot make a user's band action wait for a free worker), for the Settings button
 * and for the automatic check of a flagged section ([DesyncStore]). One check at a time. The band link is held as a draining holder: a user's band action that
 * waits for the link makes the check stop at the next file ([LinkGate.Yield]) instead of waiting for it to finish; a stopped automatic check is tried again later.
 */
object BandDataCheckJob {
    const val WHO = "Band data check"
    private const val PREFS = "band_data_check"
    /** After the link was busy or the check was interrupted, the next automatic try waits 15 s, then 30 s, ... at most 5 min. */
    private const val RETRY_MS = 15_000L
    private const val RETRY_MAX_MS = 5 * 60_000L

    val listeners = CopyOnWriteArrayList<() -> Unit>()
    @Volatile var running = false; private set
    @Volatile var automatic = false; private set
    @Volatile var sections: Set<BandSection> = emptySet(); private set
    @Volatile var message = ""; private set
    @Volatile var percent = -1; private set
    @Volatile var stopping = false; private set
    private val cancelled = AtomicBoolean(false)
    @Volatile private var retryAt = 0L
    @Volatile private var retryStreak = 0
    private fun changed() = listeners.forEach { runCatching { it() } }

    /** What the last check of each section found, kept so the Settings card can show it later: when, the verdict and the text. */
    data class Last(val at: Long, val verdict: BandDataCheck.Verdict, val detail: String)

    fun lastResults(ctx: Context): Map<BandSection, Last> = runCatching {
        val o = JSONObject(ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString("last", null) ?: return emptyMap())
        o.keys().asSequence().mapNotNull { id ->
            val section = BandSection.of(id) ?: return@mapNotNull null
            val r = o.getJSONObject(id)
            section to Last(r.getLong("at"), BandDataCheck.Verdict.valueOf(r.getString("verdict")), r.getString("detail"))
        }.toMap()
    }.getOrDefault(emptyMap())

    private fun saveLast(ctx: Context, reports: List<BandDataCheck.Report>, at: Long) {
        val all = lastResults(ctx).toMutableMap()
        reports.filter { it.verdict != BandDataCheck.Verdict.SKIPPED && !it.busy }.forEach { all[it.section] = Last(at, it.verdict, it.detail) }
        val o = JSONObject(); all.forEach { (s, l) -> o.put(s.id, JSONObject().put("at", l.at).put("verdict", l.verdict.name).put("detail", l.detail)) }
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString("last", o.toString()).apply()
    }

    /** True when a check was started. False when one is running already. [automatic]: the unattended check of flagged sections (a short wait for the link; the run is not counted as the user's). */
    fun start(context: Context, which: Set<BandSection>, automatic: Boolean): Boolean {
        val ctx = context.applicationContext
        synchronized(this) {
            if (running || which.isEmpty()) return false
            running = true; this.automatic = automatic; sections = which; message = "Starting…"; percent = 0; stopping = false; cancelled.set(false)
        }
        changed()
        Thread({ run(ctx, which, automatic) }, "band-data-check").start()
        return true
    }

    /** Stops at the next file: a check never leaves the band changed, so stopping loses nothing. */
    fun cancel() {
        if (!running) return
        stopping = true; cancelled.set(true); changed()
    }

    private fun run(ctx: Context, which: Set<BandSection>, auto: Boolean) {
        val check = BandDataCheck(AndroidBandCaches(ctx), between = { files ->
            if (cancelled.get()) throw BandDataCheck.Cancelled()
            BandLink.activity()
            if (files != null) BandLink.drainPending(files)
        })
        val band: (work: (BandFiles) -> Unit) -> Unit = { work ->
            BandLink.use(ctx, timeoutMs = 10 * 60_000L, lockWaitMs = if (auto) 1_000L else 20_000L, who = if (auto) "$WHO (automatic)" else WHO,
                drains = true, idleMs = 120_000L, cancelled = { cancelled.get() }) { files -> work(files) }
        }
        val result = try {
            // The songs come from the band's own scan after this request (seconds), not from reading all 255 slot headers (about a minute).
            check.run(which, band, progress = { p, text -> percent = p; message = text; BandLink.reportProgress(p); changed() }, music = {
                val snap = try { MusicIndexFetch.fresh(ctx) { cancelled.get() } } catch (_: java.util.concurrent.CancellationException) { throw BandDataCheck.Cancelled() }
                MusicIndex.toSlots(snap ?: throw BandFiles.BandException("the band did not publish a fresh music index; open Music on the band once"))
            })
        } catch (e: Exception) {
            BandDataCheck.Result(which.map { BandDataCheck.Report(it, BandDataCheck.Verdict.FAILED, "the check stopped (${e.message ?: e.javaClass.simpleName})") })
        }
        val now = System.currentTimeMillis()
        // A section that was read leaves its doubt; one that failed keeps the flag with the reason; one that only found the link busy changes nothing.
        result.reports.forEach { r ->
            when (r.verdict) {
                BandDataCheck.Verdict.OK, BandDataCheck.Verdict.FIXED, BandDataCheck.Verdict.ATTENTION ->
                    if (auto) DesyncStore.succeededAuto(ctx, r.section, now) else DesyncStore.clear(ctx, r.section)
                BandDataCheck.Verdict.FAILED -> if (!r.busy) DesyncStore.failed(ctx, r.section, r.detail.take(140), auto, now)
                BandDataCheck.Verdict.SKIPPED -> {}
            }
        }
        saveLast(ctx, result.reports, now)
        val unfinished = result.interrupted != null || result.reports.any { it.busy }
        if (auto && unfinished) { retryStreak++; retryAt = now + (RETRY_MS shl (retryStreak - 1).coerceAtMost(5)).coerceAtMost(RETRY_MAX_MS) } else if (!unfinished) retryStreak = 0
        BandCaches.revision++
        val done = result.reports
        synchronized(this) {
            running = false; stopping = false; percent = -1
            message = result.interrupted ?: if (done.any { it.verdict == BandDataCheck.Verdict.FAILED }) "Some sections could not be checked." else "Done."
        }
        Handler(Looper.getMainLooper()).post { BandUiJobs.refreshAll(); changed() }
    }

    /**
     * Once a second while the app is open: starts the automatic check of the flagged sections that are due ([DesyncPolicy.due]) when nothing else uses the band.
     * A user's action always wins: this never starts while the link is held or a band job of the app runs, waits only 1 s for the link, and yields at the next file.
     */
    fun tick(context: Context, now: Long = System.currentTimeMillis()) {
        val ctx = context.applicationContext
        if (running || now < retryAt || BandLink.busy || BandUiJobs.running) return
        if (SyncRunner.isRunning() || MapJob.phase != MapJob.Phase.IDLE || PosProbeJob.running || PosFeedJob.running) return
        if (android.os.Build.VERSION.SDK_INT >= 31 && ctx.checkSelfPermission(android.Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) return
        val due = DesyncPolicy.due(DesyncStore.state(ctx), now)
        if (due.isNotEmpty()) start(ctx, due.toSet(), automatic = true)
    }
}
