package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.graphics.Typeface
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import java.text.DateFormat
import java.util.Date

/** The last storage check, kept on the phone so the section shows it before the next band session. */
object BandStorageStore {
    private const val PREFS = "bandstorage"
    fun load(ctx: android.content.Context): Pair<BandStorage.Report, Long>? = runCatching {
        val p = ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE)
        BandStorage.fromJson(p.getString("report", null))?.let { it to p.getLong("at", 0) }
    }.getOrNull()
    fun save(ctx: android.content.Context, report: BandStorage.Report, at: Long) {
        ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE).edit().putString("report", BandStorage.toJson(report)).putLong("at", at).apply()
    }
    /** The latest figures-only reading (the Space probe file alone), by the card's quick button or a Music send. */
    fun saveSpace(ctx: android.content.Context, m: BandSpace.Measure, at: Long) {
        val j = org.json.JSONObject().put("part", m.part).put("at", at)
        m.user?.let { j.put("user", org.json.JSONArray().put(it.free).put(it.total)) }; m.nand?.let { j.put("nand", org.json.JSONArray().put(it.free).put(it.total)) }
        ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE).edit().putString("space", j.toString()).apply()
    }
    fun loadSpace(ctx: android.content.Context): Pair<BandSpace.Measure, Long>? = runCatching {
        val j = org.json.JSONObject(ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE).getString("space", null) ?: return null)
        fun dev(a: org.json.JSONArray?) = a?.let { BandSpace.Device(it.getLong(0), it.getLong(1)) }
        BandSpace.Measure(j.getInt("part"), dev(j.optJSONArray("user")), dev(j.optJSONArray("nand"))) to j.getLong("at")
    }.getOrNull()
    /** The newest storage figures from either a full check or a quick reading. */
    fun latestSpace(ctx: android.content.Context): Pair<BandSpace.Measure, Long>? =
        listOfNotNull(load(ctx)?.let { (r, at) -> r.space?.let { it to at } }, loadSpace(ctx)).maxByOrNull { it.second }
    fun saveApp(ctx: android.content.Context, name: String, report: BandStorage.Report, at: Long) {
        ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE).edit().putString("app:$name", BandStorage.toJson(report)).putLong("app-at:$name", at).apply()
    }
    fun loadApp(ctx: android.content.Context, name: String): Pair<BandStorage.Report, Long>? = runCatching {
        val p = ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE)
        BandStorage.fromJson(p.getString("app:$name", null))?.let { it to p.getLong("app-at:$name", 0) }
    }.getOrNull()
}

/**
 * Settings card "Band storage": how full the band is (the user and system storage as usage bars, red above 90 %), and what this project keeps on it,
 * in expandable sections (apps with their size and version, data files, diagnostic files). One button reads everything in one band session
 * ([BandStorage.check]); read only. The memory figures are the Space probe's measurement ([BandSpace]), so they are the background job's latest figures (not live, and the file carries no age).
 */
class StorageCard(private val act: Activity, private val ui: Ui) : BandUiJobs.Listener {
    private lateinit var check: Button
    private lateinit var quick: Button
    private lateinit var status: TextView
    private lateinit var content: LinearLayout
    private val bar get() = ui.color(R.color.surface_raised)
    private var catalog = BandAppUpdates.load(act)
    private val index get() = catalog.index
    private var seenRevision = BandUiJobs.revision
    private var saved: Pair<BandStorage.Report, Long>? = BandStorageStore.load(act)
    private var quickSpace: Pair<BandSpace.Measure, Long>? = BandStorageStore.loadSpace(act)
    private val open = HashSet<String>()                     // sections the user expanded, kept across a redraw

    fun build(): View {
        BandUiJobs.observe(this)
        status = ui.status()
        content = ui.column()
        check = ui.primary(act.getString(R.string.storage_check)) { run(full = true) }
        quick = ui.secondary(act.getString(R.string.storage_quick)) { run(full = false) }
        val card = ui.card(ui.heading(act.getString(R.string.storage_title)), ui.body(act.getString(R.string.storage_body)), ui.row(quick, check, gravity = Gravity.START), status, content)
        render(); bandJobChanged()
        return card
    }

    override fun bandJobChanged() {
        if (!::check.isInitialized || act.isDestroyed || act.isFinishing) return
        ui.enable(check, !BandUiJobs.running); ui.enable(quick, !BandUiJobs.running)
        if (BandUiJobs.owner != OWNER) return
        if (BandUiJobs.running) { ui.bandResult(check, status, BandUiJobs.message, Ui.Outcome.PENDING); return }
        val fresh = seenRevision != BandUiJobs.revision; seenRevision = BandUiJobs.revision
        if (BandUiJobs.error) { ui.bandResult(check, status, BandUiJobs.message, Ui.Outcome.FAIL, fresh); return }
        ui.bandResult(check, status, BandUiJobs.message, Ui.Outcome.OK, fresh)
        render()
    }

    private fun render() {
        catalog = BandAppUpdates.load(act)
        content.removeAllViews()
        quickSpace = BandStorageStore.loadSpace(act)
        val newest = listOfNotNull(saved?.let { (r, at) -> r.space?.let { it to at } }, quickSpace).maxByOrNull { it.second }
        val (report, at) = saved ?: run {
            if (newest != null) content.addView(memory(newest.first, newest.second))
            else content.addView(ui.muted(act.getString(R.string.storage_empty)).apply { setPadding(0, ui.dp(10), 0, 0) })
            return
        }
        content.addView(if (newest != null) memory(newest.first, newest.second) else memory(null, at))
        val apps = report.apps()
        content.addView(section("apps", act.getString(R.string.storage_apps, apps.size, BandSpace.size(apps.sumOf { it.size.toLong() })), apps.map { appRow(it, report) }.ifEmpty { listOf(ui.muted(act.getString(R.string.storage_none))) }))
        listOf(BandStorage.Group.DATA to R.string.storage_data, BandStorage.Group.PROBE to R.string.storage_diag).forEach { (g, title) ->
            val files = report.group(g).filter { it.state == BandStorage.State.PRESENT }
            content.addView(section(g.name, act.getString(title, files.size, BandSpace.size(files.sumOf { it.size.toLong() })), files.map { fileRow(it, report) }.ifEmpty { listOf(ui.muted(act.getString(R.string.storage_none))) }))
        }
        val ours = report.total
        val overLimit = report.entries.filter { it.state == BandStorage.State.OVER_LIMIT }
        if (overLimit.isNotEmpty()) content.addView(ui.muted(act.getString(R.string.storage_incomplete, overLimit.joinToString { it.known.path })).apply { setPadding(0, ui.dp(8), 0, 0) })
        val user = report.space?.user
        content.addView(ui.muted(if (user != null) act.getString(R.string.storage_total_share, BandSpace.size(ours), BandSpace.percent(ours.toDouble() / user.total)) else act.getString(R.string.storage_total, BandSpace.size(ours))).apply { setPadding(0, ui.dp(14), 0, 0) })
        content.addView(ui.muted(act.getString(R.string.storage_checked, DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(Date(at)))).apply { setPadding(0, ui.dp(2), 0, 0) })
    }

    /** The two storage devices as bars; a hint when the band has no measurement yet. */
    private fun memory(m: BandSpace.Measure?, at: Long): View {
        val box = ui.column().apply { setPadding(0, ui.dp(14), 0, ui.dp(4)) }
        if (m == null) { box.addView(ui.card(ui.text(act.getString(R.string.storage_nomeasure_title), 15f, bold = true), ui.muted(act.getString(R.string.storage_nomeasure)).apply { setPadding(0, ui.dp(4), 0, 0) })
            .apply { (layoutParams as LinearLayout.LayoutParams).topMargin = 0 }); return box }
        m.user?.let { box.addView(device(act.getString(R.string.storage_user), act.getString(R.string.storage_user_note), it)) }
        m.nand?.let { box.addView(device(act.getString(R.string.storage_system), act.getString(R.string.storage_system_note), it)) }
        box.addView(ui.muted(act.getString(R.string.storage_measured_note, DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(Date(at)))).apply { textSize = 12f; setPadding(0, ui.dp(2), 0, 0) })
        return box
    }

    private fun device(title: String, note: String, d: BandSpace.Device): View {
        val full = d.full
        val tint = ui.color(if (full) R.color.danger_strong else R.color.band_ok)
        val col = ui.column().apply { setPadding(0, ui.dp(8), 0, ui.dp(8)) }
        col.addView(ui.titleRow(ui.text(title, 15f, bold = true), null, ui.text(BandSpace.percent(d.fraction), 15f, tint, bold = true)))
        col.addView(UsageBar(act, bar, 12).apply { set(d.fraction, tint) }, LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(6) })
        col.addView(ui.muted(act.getString(if (full) R.string.storage_free_of_full else R.string.storage_free_of, BandSpace.size(d.free), BandSpace.size(d.total))).apply { setPadding(0, ui.dp(5), 0, 0) })
        col.addView(ui.muted(note).apply { textSize = 12f })
        return col
    }

    private fun section(key: String, title: String, rows: List<View>): View {
        val c = ui.collapsible(title, *rows.toTypedArray())
        c.expand(key in open)
        c.view.getChildAt(0).setOnClickListener { c.expand(!c.expanded); if (c.expanded) open += key else open -= key }
        return c.view
    }

    /** An installed app: icon, name, version and size, and a small bar for its share of what this app keeps on the band. */
    private fun appRow(a: BandStorage.AppUse, r: BandStorage.Report): View {
        val entry = index.entries.firstOrNull { it.name == a.name }
        val icon = ImageView(act).apply { scaleType = ImageView.ScaleType.FIT_CENTER; contentDescription = a.name }
        val hasIcon = entry != null && (BandVisuals.appIcon(icon, entry.name) || BandIcons.bitmap(act, entry, catalog)?.also { icon.setImageBitmap(it) } != null)
        val version = index.versionOf(a.name, a.sha256)?.let { " · v$it" } ?: ""
        val line = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        if (hasIcon) line.addView(icon, LinearLayout.LayoutParams(ui.dp(34), ui.dp(34)).apply { marginEnd = ui.dp(10) })
        line.addView(ui.column().apply { addView(ui.text(a.name, 14f)); addView(ui.muted(act.getString(R.string.storage_slot_line, a.slot) + version).apply { textSize = 12f }) }, LinearLayout.LayoutParams(0, -2, 1f))
        line.addView(ui.text(BandSpace.size(a.size.toLong()), 14f))
        return share(line, a.size.toLong(), r.total)
    }

    private fun fileRow(e: BandStorage.Entry, r: BandStorage.Report): View {
        val line = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        line.addView(ui.column().apply { addView(ui.text(e.known.label, 14f)); addView(ui.muted(e.known.path).apply { textSize = 11f; typeface = Typeface.MONOSPACE }) }, LinearLayout.LayoutParams(0, -2, 1f))
        line.addView(ui.text(BandSpace.size(e.size.toLong()), 14f))
        return share(line, e.size.toLong(), r.total)
    }

    private fun share(line: View, size: Long, total: Long): View = ui.column().apply {
        setPadding(0, ui.dp(8), 0, ui.dp(4)); addView(line)
        addView(UsageBar(act, bar, 4).apply { set(if (total > 0) size.toDouble() / total else 0.0, ui.color(R.color.text_secondary)) }, LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(6) })
    }

    private fun busyElsewhere() = SyncRunner.isRunning() || MapJob.phase == MapJob.Phase.SENDING || PosProbeJob.running || BandLink.busyForRequests

    private fun run(full: Boolean) {
        if (BandUiJobs.running) return
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); ui.setStatus(status, act.getString(R.string.tiles_allow_nearby)); return
        }
        if (busyElsewhere()) { ui.setStatus(status, BandLink.busyText(act.getString(R.string.map_send_busy)), true); return }
        if (!BandUiJobs.begin(OWNER, act.getString(if (full) R.string.storage_running else R.string.storage_quick_running))) return
        try {
            Execution.worker.execute {
                if (!full) {
                    val quickOutcome = runCatching { BandLink.use(act.applicationContext, timeoutMs = 60_000, who = OWNER) { files -> BandSpace.parse(files.read(BandSpace.PATH, BandSpace.MAX)) } }
                    act.runOnUiThread {
                        quickOutcome.onSuccess { m ->
                            if (m == null) BandUiJobs.finish(act.getString(R.string.storage_quick_none), true)
                            else { BandStorageStore.saveSpace(act, m, System.currentTimeMillis()); BandUiJobs.finish(act.getString(R.string.storage_quick_done)) }
                        }.onFailure { BandUiJobs.finish(errorText(it), true) }
                    }
                    return@execute
                }
                val outcome = runCatching {
                    BandLink.use(act.applicationContext, timeoutMs = 150_000, who = OWNER) { files ->
                        BandStorage.check(files, progress = { done, total -> BandLink.reportRange(0, 99, done, total); act.runOnUiThread { BandUiJobs.reportProgress(done * 100 / total, act.getString(R.string.storage_running_n, done, total)) } })
                    }
                }
                act.runOnUiThread {
                    outcome.onSuccess { r ->
                        val now = System.currentTimeMillis(); saved = r to now; BandStorageStore.save(act, r, now)
                        BandUiJobs.finish(act.getString(if (r.space == null) R.string.storage_done_nomeasure else R.string.storage_done))
                    }.onFailure { BandUiJobs.finish(errorText(it), true) }
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) { BandUiJobs.finish(act.getString(R.string.busy), true) }
    }

    private fun errorText(e: Throwable): String = when {
        e is LinkException && e.kind == SyncError.BAND_BUSY -> e.message ?: act.getString(R.string.busy)
        e is LinkException && e.kind == SyncError.BAND_ERROR -> act.getString(R.string.err_BAND_ERROR, e.message)
        e is LinkException -> act.getString(act.resources.getIdentifier("err_${e.kind.name}", "string", act.packageName).takeIf { it != 0 } ?: R.string.busy)
        else -> act.getString(R.string.err_BAND_ERROR, e.message ?: e.javaClass.simpleName)
    }

    private companion object { const val OWNER = "Band storage" }
}
