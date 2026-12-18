package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.view.View
import android.widget.*
import org.json.JSONArray

/**
 * Settings card "Shortcuts": the 2 x 4 grid of the Shortcuts band app, kept in /user/shortcuts.cfg on the band.
 * Tap a cell to pick an installed app not used in another cell, move the cell (swap with its neighbour) or clear it.
 * Read from band loads the 16 app slots and the file in one band session; Save to band writes and reads back in one session.
 */
class ShortcutsCard(private val act: Activity, private val ui: Ui, private val openInstallPage: () -> Unit = {}) : BandUiJobs.Listener {
    private val prefs = act.getSharedPreferences("shortcuts", android.content.Context.MODE_PRIVATE)
    private var cells = ShortcutsModel.decodeSaved(prefs.getString("selection", null)) ?: ShortcutsModel.EMPTY
    private var names: List<String?> = loadNames()
    private val working get() = BandUiJobs.running
    private val buttons = ArrayList<LinearLayout>()
    private var dirty = prefs.getBoolean("dirty", false)
    private lateinit var status: TextView
    private lateinit var draft: TextView
    private lateinit var read: Button
    private lateinit var save: Button
    private lateinit var notice: TextView
    private lateinit var gridFrame: LinearLayout

    private fun loadNames(): List<String?> = runCatching {
        val a = JSONArray(prefs.getString("names", null) ?: return@runCatching List<String?>(BandInstall.SLOTS) { null })
        List(BandInstall.SLOTS) { if (a.isNull(it)) null else a.getString(it) }
    }.getOrDefault(List(BandInstall.SLOTS) { null })

    private fun remember() {
        val a = JSONArray(); names.forEach { if (it == null) a.put(org.json.JSONObject.NULL) else a.put(it) }
        prefs.edit().putString("selection", ShortcutsModel.encodeSaved(cells)).putString("names", a.toString()).apply()
    }

    override fun bandJobChanged() {
        if (!::status.isInitialized || act.isDestroyed || act.isFinishing) return
        if (!BandUiJobs.running && (BandUiJobs.owner == "Shortcuts" || seenCaches != BandCaches.revision)) {
            seenCaches = BandCaches.revision
            cells = ShortcutsModel.decodeSaved(prefs.getString("selection", null)) ?: ShortcutsModel.EMPTY
            names = loadNames(); dirty = prefs.getBoolean("dirty", false)
        }
        if (BandUiJobs.owner == "Shortcuts") showResult()
        render()
    }

    private var seenRevision = BandUiJobs.revision
    private var seenCaches = BandCaches.revision
    /** The job's line under the buttons; a finished save glows Save to band green or red once. */
    private fun showResult() {
        if (BandUiJobs.running) { ui.bandResult(save, status, BandUiJobs.message, Ui.Outcome.PENDING); return }
        if (!BandUiJobs.command) { ui.bandResult(save, status, BandUiJobs.message, if (BandUiJobs.error) Ui.Outcome.FAIL else Ui.Outcome.PENDING); return }
        val fresh = seenRevision != BandUiJobs.revision; seenRevision = BandUiJobs.revision
        ui.bandResult(save, status, BandUiJobs.message, if (BandUiJobs.error) Ui.Outcome.FAIL else Ui.Outcome.OK, fresh)
    }

    fun build(): View {
        seenRevision = BandUiJobs.revision
        BandUiJobs.observe(this)
        status = ui.status()
        buttons.clear()
        // The band-shaped 2 x 4 grid (prototype .bandgrid: 174 x 273, #090909, 5dp #444 border, radius 23).
        val grid = ui.column().also { gridFrame = it }.apply {
            background = android.graphics.drawable.GradientDrawable().apply { setColor(0xFF090909.toInt()); setStroke(ui.dp(5), 0xFF444444.toInt()); cornerRadius = ui.dp(23).toFloat() }
            setPadding(ui.dp(13), ui.dp(18), ui.dp(13), ui.dp(18)); clipChildren = false
        }
        for (row in 0 until BandInstall.SHORTCUT_COUNT / ShortcutsModel.COLUMNS) {
            val line = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; clipChildren = false }
            for (col in 0 until ShortcutsModel.COLUMNS) {
                val i = row * ShortcutsModel.COLUMNS + col
                val cell = ui.column().apply { gravity = android.view.Gravity.CENTER; setBackgroundResource(R.drawable.bg_cell); setPadding(ui.dp(2), ui.dp(2), ui.dp(2), ui.dp(2)); }
                buttons += cell
                line.addView(cell, LinearLayout.LayoutParams(0, -1, 1f).apply { setMargins(ui.dp(2), ui.dp(2), ui.dp(2), ui.dp(2)) })
            }
            grid.addView(line, LinearLayout.LayoutParams(-1, 0, 1f))
        }
        // Hold a chosen app and drag it over the grid: the other cells slide aside live; the new order is a draft until Save to band.
        ReorderGroup(buttons.toList(), { !working }, { cells[it] != ShortcutsModel.NONE }, { choose(it) }, { perm ->
            cells = perm.map { cells[it] }; dirty = true; prefs.edit().putBoolean("dirty", true).apply(); remember(); render()
        }, ui::dp).install()
        val page = ui.column().apply { gravity = android.view.Gravity.CENTER_HORIZONTAL; clipChildren = false }
        page.addView(DesyncChip(act, ui, setOf(BandSection.SHORTCUTS, BandSection.APPS)).view)
        notice = ui.muted(act.getString(R.string.shortcuts_not_installed)).apply { gravity = android.view.Gravity.CENTER; visibility = View.GONE; setPadding(0, ui.dp(8), 0, 0); setOnClickListener { openInstallPage() } }
        page.addView(notice)
        page.addView(grid, LinearLayout.LayoutParams(ui.dp(174), ui.dp(273)).apply { topMargin = ui.dp(18); bottomMargin = ui.dp(10) })
        draft = ui.muted("").apply { gravity = android.view.Gravity.CENTER }
        read = ui.secondary(act.getString(R.string.shortcuts_read)) { confirmRead() }
        save = ui.primary(act.getString(R.string.shortcuts_save)) { run(true) }
        page.addView(draft); page.addView(ui.row(read, save)); page.addView(status)
        bandJobChanged()
        return page
    }


    /** Called when the screen is shown or a job that holds the band link changes. */
    fun render() {
        if (!::read.isInitialized) return
        val installed = BandUiJobs.installedNames(names)
        if (installed != names) { names = installed; remember() }
        cells.forEachIndexed { i, s ->
            buttons[i].removeAllViews()
            val icon = ImageView(act).apply { layoutParams = LinearLayout.LayoutParams(ui.dp(30), ui.dp(30)); scaleType = ImageView.ScaleType.FIT_CENTER }
            if (s != ShortcutsModel.NONE && BandVisuals.appIcon(icon, names.getOrNull(s))) buttons[i].addView(icon)
            else buttons[i].addView(ui.text(if (s == ShortcutsModel.NONE) "＋" else label(s).take(1), 16f))
            if (s != ShortcutsModel.NONE) buttons[i].addView(ui.text(label(s), 9f).apply { gravity = android.view.Gravity.CENTER; textAlignment = View.TEXT_ALIGNMENT_CENTER; layoutParams = LinearLayout.LayoutParams(-1, -2); maxLines = 1; ellipsize = android.text.TextUtils.TruncateAt.END })
            buttons[i].contentDescription = "Edit cell ${i + 1}: ${if (s == ShortcutsModel.NONE) "empty" else label(s)}"
        }
        draft.text = if (dirty) "Unsaved changes" else "No changes"
        val busy = working
        // The band was read and has no Shortcuts app: the grid is greyed out and tapping it opens the app's install page.
        val missing = missing()
        notice.visibility = if (missing) View.VISIBLE else View.GONE
        gridFrame.isClickable = missing; gridFrame.setOnClickListener(if (missing) View.OnClickListener { openInstallPage() } else null)
        gridFrame.background = android.graphics.drawable.GradientDrawable().apply { setColor(if (missing) 0xFF2A2A2A.toInt() else 0xFF090909.toInt()); setStroke(ui.dp(5), 0xFF444444.toInt()); cornerRadius = ui.dp(23).toFloat() }
        buttons.forEach {
            it.isEnabled = !busy; it.alpha = if (busy) .5f else 1f
            if (missing) it.background = ui.rounded(0xFF3A3A3A.toInt(), 10) else it.setBackgroundResource(R.drawable.bg_cell)
            it.greyIcons(missing)
        }
        ui.enable(read, !busy && !missing); ui.enable(save, !busy && !missing)
    }

    /** Greys a cell and its icon (black and white, lighter background) while the Shortcuts app is missing. */
    private fun LinearLayout.greyIcons(grey: Boolean) {
        val paint = if (grey) android.graphics.ColorMatrixColorFilter(android.graphics.ColorMatrix().apply { setSaturation(0f) }) else null
        for (k in 0 until childCount) (getChildAt(k) as? ImageView)?.colorFilter = paint
    }

    /** The band was read and has no Shortcuts app (before any read nothing is known, so the grid stays usable). */
    private fun missing() = names.any { it != null } && ShortcutsModel.APP_NAME !in names

    private fun label(slot: Int): String = when {
        slot == ShortcutsModel.NONE -> act.getString(R.string.shortcuts_empty)
        names.getOrNull(slot) != null -> names[slot]!!
        else -> act.getString(R.string.shortcuts_unknown, slot)
    }

    /** The cell picker (prototype "Cell N"): move buttons and Clear on top, then the apps not used in another cell. */
    private fun choose(cell: Int) {
        if (working) return
        if (missing()) { openInstallPage(); return }
        val slots = ShortcutsModel.options(names, cells, cell).let { base -> if (cells[cell] != ShortcutsModel.NONE && cells[cell] !in base) base + cells[cell] else base }
        val list = ui.column().apply { setPadding(ui.dp(20), ui.dp(4), ui.dp(20), ui.dp(8)) }
        val dialog = AppDialog.Builder(act).setTitle(act.getString(R.string.shortcuts_pick, cell + 1))
            .setView(ScrollView(act).apply { addView(list) }).setNegativeButton(R.string.cancel, null).create()
        fun apply(change: () -> Unit) { change(); dirty = true; prefs.edit().putBoolean("dirty", true).apply(); remember(); render(); dialog.dismiss() }
        list.addView(ui.muted("Choose an app. To reorder, hold a chosen app for a second, then drag it to another cell."))
        val moves = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; gravity = android.view.Gravity.CENTER; setPadding(0, ui.dp(6), 0, ui.dp(6)) }
        val clear = ui.secondary(act.getString(R.string.shortcuts_clear)) { apply { cells = ShortcutsModel.clear(cells, cell) } }.apply { background = ui.rounded(0xFF444444.toInt(), 12); setPadding(ui.dp(11), 0, ui.dp(11), 0) }
        ui.enable(clear, cells[cell] != ShortcutsModel.NONE); moves.addView(clear)
        list.addView(moves)
        if (slots.isEmpty()) list.addView(ui.muted(act.getString(R.string.shortcuts_none_left)))
        if (names.all { it == null }) list.addView(ui.muted("Read from band to choose installed apps."))
        slots.forEach { s -> list.addView(BandPicker.row(ui, label(s), names.getOrNull(s), false) { apply { cells = ShortcutsModel.set(cells, cell, s) } }) }
        dialog.show()
    }

    private fun confirmRead() {
        if (!dirty) { run(false); return }
        AppDialog.Builder(act).setTitle("Replace draft?").setMessage("Reading from the band will replace your unsaved shortcuts.")
            .setPositiveButton("Read") { _, _ -> run(false) }.setNegativeButton(R.string.cancel, null).show()
    }

    private fun busyElsewhere() = SyncRunner.isRunning() || MapJob.phase == MapJob.Phase.SENDING || PosProbeJob.running || BandLink.busyForRequests

    private fun run(write: Boolean) {
        if (working) return
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); setStatus(act.getString(R.string.tiles_allow_nearby), false); return
        }
        if (busyElsewhere()) { setStatus(BandLink.busyText(act.getString(R.string.map_send_busy)), true); return }
        val toWrite = cells.toList()
        if (!BandUiJobs.begin("Shortcuts", act.getString(if (write) R.string.shortcuts_saving else R.string.shortcuts_reading))) return
        try {
            Execution.worker.execute {
                val outcome = runCatching {
                    BandLink.use(act.applicationContext, who = "Shortcuts") { files ->
                        if (write) { BandInstall.writeShortcutsCfg(files, BandInstall.encodeShortcutsCfg(toWrite)) { BandLink.reportProgress(InstallProgress.cfgPercent(it)) }; null }
                        else {
                            val table = BandInstall.list(files) { done -> BandLink.reportProgress(done * 90 / BandInstall.SLOTS) }
                            val cfg = files.readRetry(BandInstall.SHORTCUTS_CFG, 64 * 1024, BandLink.rangeCallback(90, 100))
                            ReadResult(table, ShortcutsModel.fromBand(cfg))
                        }
                    }
                }
                act.runOnUiThread {
                    outcome.onSuccess { r ->
                        if (write) { dirty = false; prefs.edit().putBoolean("dirty", false).apply(); BandUiJobs.finish(act.getString(R.string.shortcuts_saved), false, true) }
                        else {
                            val (table, cfg) = (r as ReadResult).let { it.table to it.cfg }
                            BandUiJobs.appTable = table
                            DesyncStore.clear(act.applicationContext, BandSection.SHORTCUTS); DesyncStore.clear(act.applicationContext, BandSection.APPS)      // the config and all 16 slots were just read in full
                            // The 16 slots were just read in full: keep them for the Band apps card, which would otherwise read them again.
                            runCatching { BandAppsCache.save(act.applicationContext, table, System.currentTimeMillis()) }
                            names = table.map { it?.name }; cells = cfg.first; dirty = false; prefs.edit().putBoolean("dirty", false).apply(); remember()
                            BandUiJobs.finish(act.getString(if (cfg.second) R.string.shortcuts_read_empty else R.string.shortcuts_read_done, names.count { it != null }))
                            if (cfg.second) ui.failureDialog("No shortcuts found", "The band has no shortcuts, so all cells are empty. If you expected some, read again before saving: saving replaces what the band holds.")
                        }
                    }.onFailure {
                        // A write that stopped after it started leaves the file on the band in an unknown state (the read-back is the check).
                        if (write && it is BandInstall.WriteFailed) DesyncStore.flag(act.applicationContext, BandSection.SHORTCUTS, "saving to the band stopped part-way: ${it.message}")
                        BandUiJobs.finish(errorText(it), true, write)
                        ui.failureDialog(if (write) "Shortcuts not saved" else "Shortcuts not read", "shortcuts", it, write, retry = { run(write) }, readFromBand = { run(false) })
                    }
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) { BandUiJobs.finish(act.getString(R.string.busy), true) }
    }

    private class ReadResult(val table: List<BandInstall.Slot?>, val cfg: Pair<List<Int>, Boolean>)

    private fun errorText(e: Throwable): String = when {
        e is LinkException && e.kind == SyncError.BAND_BUSY -> e.message ?: act.getString(R.string.busy)
        e is LinkException && e.kind == SyncError.BAND_ERROR -> act.getString(R.string.err_BAND_ERROR, e.message)
        e is LinkException -> act.getString(act.resources.getIdentifier("err_${e.kind.name}", "string", act.packageName).takeIf { it != 0 } ?: R.string.busy)
        else -> act.getString(R.string.err_BAND_ERROR, e.message ?: e.javaClass.simpleName)
    }

    private fun setStatus(text: String, error: Boolean) = ui.setStatus(status, text, error)
}
