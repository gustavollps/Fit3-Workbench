package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.view.View
import android.view.MotionEvent
import android.view.Gravity
import kotlin.math.roundToInt
import android.widget.*
import org.json.JSONArray

/**
 * Settings card "Tiles": which installed hub app each of the five blanked stock tiles (world clock, together, stress, steps, food) hosts,
 * kept in /user/tiles.cfg on the band (docs/tiles-feasibility.md). Read from band loads the 16 app slots and the current file in one band session;
 * Save to band writes the file in one session. The last selection and app names are kept in SharedPreferences.
 */
class TilesCard(private val act: Activity, private val ui: Ui) : BandUiJobs.Listener {
    private val prefs = act.getSharedPreferences("tiles", android.content.Context.MODE_PRIVATE)
    /** World clock and Together exist only on the Samsung phone's stock tile set; on other phones the carousel starts at the third tile ([first] hides the leading two). */
    private val first = if (android.os.Build.MANUFACTURER.equals("samsung", ignoreCase = true)) 0 else 2
    private val tileNames = intArrayOf(R.string.tile_world, R.string.tile_together, R.string.tile_stress, R.string.tile_steps, R.string.tile_food).drop(first).toIntArray()
    private var selection = TilesModel.decodeSaved(prefs.getString("selection", null)) ?: BandInstall.TILE_DEFAULTS
    private var names: List<String?> = loadNames()
    private val working get() = BandUiJobs.running
    private var position = 0
    private var dirty = prefs.getBoolean("dirty", false)
    private lateinit var carousel: TileCarousel
    private lateinit var previews: LinearLayout
    private lateinit var tileTitle: TextView
    private lateinit var catalog: LinearLayout
    private lateinit var catalogTitle: TextView
    private lateinit var draft: TextView
    private lateinit var status: TextView
    private lateinit var warning: TextView
    private lateinit var read: Button
    private lateinit var save: Button

    private fun loadNames(): List<String?> = runCatching {
        val a = JSONArray(prefs.getString("names", null) ?: return@runCatching List<String?>(BandInstall.SLOTS) { null })
        List(BandInstall.SLOTS) { if (a.isNull(it)) null else a.getString(it) }
    }.getOrDefault(List(BandInstall.SLOTS) { null })

    private fun remember() {
        val a = JSONArray(); names.forEach { if (it == null) a.put(org.json.JSONObject.NULL) else a.put(it) }
        prefs.edit().putString("selection", TilesModel.encodeSaved(selection)).putString("names", a.toString()).apply()
    }

    override fun bandJobChanged() {
        if (!::status.isInitialized || act.isDestroyed || act.isFinishing) return
        if (!BandUiJobs.running && (BandUiJobs.owner == "Tiles" || seenCaches != BandCaches.revision)) {
            seenCaches = BandCaches.revision
            selection = TilesModel.decodeSaved(prefs.getString("selection", null)) ?: BandInstall.TILE_DEFAULTS
            names = loadNames(); dirty = prefs.getBoolean("dirty", false)
        }
        if (BandUiJobs.owner == "Tiles") showResult()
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

    private lateinit var counter: TextView
    private lateinit var assigned: TextView

    fun build(): View {
        seenRevision = BandUiJobs.revision
        BandUiJobs.observe(this)
        status = ui.status()
        warning = ui.muted("").apply { setPadding(0, ui.dp(12), 0, 0); gravity = android.view.Gravity.CENTER }
        val card = ui.column().apply { gravity = Gravity.CENTER_HORIZONTAL; setPadding(0, ui.dp(20), 0, ui.dp(20)) }
        counter = ui.muted("").apply { gravity = Gravity.CENTER; background = ui.rounded(0xFF303030.toInt(), 20); setPadding(ui.dp(18), ui.dp(5), ui.dp(18), ui.dp(5)) }
        card.addView(counter, LinearLayout.LayoutParams(-2, -2).apply { gravity = Gravity.CENTER; bottomMargin = ui.dp(8) })
        previews = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        carousel = TileCarousel().apply { addView(previews); contentDescription = "Tile positions. Swipe left or right to select." }
        card.addView(carousel, LinearLayout.LayoutParams(-1, ui.dp(250)))
        tileTitle = ui.heading("").apply { gravity = Gravity.CENTER }
        card.addView(tileTitle, LinearLayout.LayoutParams(-1, -2))
        fun step(text: String, by: Int) = ui.centeredGlyph(text, 24f, R.drawable.bg_button_secondary) {
            carousel.select((position + by).coerceIn(0, tileNames.lastIndex), true)
        }.apply { contentDescription = if (by < 0) "Previous tile" else "Next tile" }
        card.addView(ui.row(step("‹", -1), ui.muted("Swipe to browse"), step("›", 1)))
        assigned = ui.muted("").apply { gravity = Gravity.CENTER }; card.addView(assigned, LinearLayout.LayoutParams(-1, -2))
        card.addView(warning)
        val panel = ui.column().apply {
            background = ui.rounded(0xFF171719.toInt(), 28)
            setPadding(ui.dp(18), ui.dp(20), ui.dp(18), ui.dp(16))
        }
        panel.addView(ui.heading("Choose a tile"))
        catalogTitle = ui.muted("")
        panel.addView(catalogTitle)
        catalog = ui.column()
        panel.addView(catalog)
        draft = ui.muted("")
        read = ui.secondary(act.getString(R.string.tiles_read)) { confirmRead() }
        save = ui.primary(act.getString(R.string.tiles_save)) { run(true) }
        val bottom = ui.column().apply { setPadding(0, ui.dp(14), 0, ui.dp(14)) }
        bottom.addView(ui.titleRow(draft, null, ui.row(read, save, gravity = android.view.Gravity.END)))
        bottom.addView(status)
        val page = ui.column(); page.addView(DesyncChip(act, ui, setOf(BandSection.TILES, BandSection.APPS)).view); page.addView(card); page.addView(bottom); page.addView(panel)
        bandJobChanged()
        return page
    }

    /** Called when the screen is shown or a job that holds the band link changes. */
    fun render() {
        if (!::read.isInitialized) return
        val installed = BandUiJobs.installedNames(names)
        if (installed != names) { names = installed; remember() }
        previews.removeAllViews()
        tileNames.indices.forEach { index ->
            val slot = selection[index + first]
            val item = ui.column().apply { gravity = Gravity.CENTER; isClickable = true; setOnClickListener { carousel.select(index, true) } }
            item.addView(BandPicker.framedTile(ui, names.getOrNull(slot), if (slot == BandInstall.TILE_NONE) act.getString(tileNames[index]) else if (slot == BandInstall.TILE_ORIGINAL) "Original ${act.getString(tileNames[index])}" else null, 150))
            previews.addView(item, LinearLayout.LayoutParams(ui.dp(170), -1))
        }
        carousel.post { carousel.select(position, false) }
        updateSelection()
        draft.text = if (dirty) "Unsaved changes" else "No changes"
        listOf(read, save).forEach { ui.enable(it, !working) }
    }

    private fun updateSelection() {
        val slot = selection[position + first]
        counter.text = "${position + 1} / ${tileNames.size}"
        tileTitle.text = act.getString(tileNames[position])
        assigned.text = when (slot) { BandInstall.TILE_NONE -> "No app assigned"; BandInstall.TILE_ORIGINAL -> "Original tile"; else -> "Custom app assigned" }
        catalogTitle.text = "For ${act.getString(tileNames[position])} · tap a preview to assign"
        renderCatalog()
        val dup = slot != BandInstall.TILE_NONE && slot in TilesModel.duplicates(selection)
        warning.text = if (dup) act.getString(R.string.tiles_duplicate) else ""
        warning.visibility = if (dup) View.VISIBLE else View.GONE
    }

    /** Dragging follows the finger; release or fling settles on a fixed host position. */
    private inner class TileCarousel : HorizontalScrollView(act) {
        private val itemWidth = ui.dp(170)
        private var flung = false
        init { isHorizontalScrollBarEnabled = false; overScrollMode = View.OVER_SCROLL_NEVER; isFillViewport = false; clipToPadding = false }
        override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
            super.onSizeChanged(w, h, oldw, oldh)
            val edge = ((w - itemWidth) / 2).coerceAtLeast(0)
            setPadding(edge, 0, edge, 0)
            post { select(position, false); updateScales(scrollX) }
        }
        override fun onScrollChanged(l: Int, t: Int, oldl: Int, oldt: Int) {
            super.onScrollChanged(l, t, oldl, oldt)
            updateScales(l)
            val current = (l.toFloat() / itemWidth).roundToInt().coerceIn(0, tileNames.lastIndex)
            if (current != position) { position = current; updateSelection() }
        }
        private fun updateScales(l: Int) {
            for (i in 0 until previews.childCount) {
                val distance = (kotlin.math.abs(l - i * itemWidth).toFloat() / itemWidth).coerceIn(0f, 1f)
                previews.getChildAt(i).apply { scaleX = 1f - .22f * distance; scaleY = scaleX; alpha = 1f - .3f * distance }
            }
        }
        override fun onTouchEvent(event: MotionEvent): Boolean {
            if (event.actionMasked == MotionEvent.ACTION_DOWN) flung = false
            val handled = super.onTouchEvent(event)
            if (event.actionMasked == MotionEvent.ACTION_UP && !flung || event.actionMasked == MotionEvent.ACTION_CANCEL) select(position, true)
            return handled
        }
        override fun fling(velocityX: Int) {
            flung = true
            val target = if (kotlin.math.abs(velocityX) > 400) {
                if (velocityX > 0) kotlin.math.floor(scrollX.toDouble() / itemWidth).toInt() + 1
                else kotlin.math.ceil(scrollX.toDouble() / itemWidth).toInt() - 1
            } else (scrollX.toFloat() / itemWidth).roundToInt()
            select(target.coerceIn(0, tileNames.lastIndex), true)
        }
        fun select(index: Int, animate: Boolean) {
            if (animate) smoothScrollTo(index * itemWidth, 0) else scrollTo(index * itemWidth, 0)
            position = index; updateSelection(); updateScales(scrollX)
            if (animate) announceForAccessibility("${act.getString(tileNames[index])}, position ${index + 1} of ${tileNames.size}")
        }
    }

    private fun label(slot: Int): String = when {
        slot == BandInstall.TILE_NONE -> act.getString(R.string.tiles_none)
        slot == BandInstall.TILE_ORIGINAL -> "Original ${act.getString(tileNames[position])}"
        names.getOrNull(slot) != null -> names[slot]!!
        else -> act.getString(R.string.tiles_unknown_slot, slot)
    }

    private fun renderCatalog() {
        catalog.removeAllViews()
        val slots = TilesModel.optionsFor(names, selection[position + first], position + first)
        if (names.all { it == null }) catalog.addView(ui.muted("Read from band to see installed apps.").apply { setPadding(0, ui.dp(12), 0, 0) })
        val grid = Ui.FlowRow(act, ui.dp(8), ui.dp(12), Gravity.START).apply { setPadding(0, ui.dp(14), 0, 0) }
        slots.forEach { slot ->
            val selected = slot == selection[position + first]
            val item = ui.column().apply {
                gravity = Gravity.CENTER_HORIZONTAL
                isEnabled = !working
                alpha = if (working) .5f else 1f
                contentDescription = "${label(slot)}${if (selected) ", selected" else ""}"
                isClickable = true
                setOnClickListener {
                    if (!working && selection[position + first] != slot) {
                        selection = selection.toMutableList().also { it[position + first] = slot }; dirty = true
                        prefs.edit().putBoolean("dirty", true).apply(); remember(); render()
                    }
                }
            }
            val thumb = BandPicker.framedTile(ui, names.getOrNull(slot), if (slot == BandInstall.TILE_NONE) "Empty" else if (slot == BandInstall.TILE_ORIGINAL) "Original" else null, 86)
            item.addView(thumb)
            item.addView(ui.text(label(slot), 13f).apply {
                gravity = Gravity.TOP or Gravity.CENTER_HORIZONTAL; minLines = 2; maxLines = 2; setPadding(0, ui.dp(6), 0, 0)
            }, LinearLayout.LayoutParams(ui.dp(92), -2))
            item.addView(ui.text(if (selected) "Selected" else "", 11f, 0xFFB7E86A.toInt()).apply { gravity = Gravity.CENTER }, LinearLayout.LayoutParams(ui.dp(92), -2))
            grid.addView(item, android.view.ViewGroup.MarginLayoutParams(ui.dp(92), -2))
        }
        catalog.addView(grid, LinearLayout.LayoutParams(-1, -2))
    }

    private fun confirmRead() {
        if (!dirty) { run(false); return }
        AppDialog.Builder(act).setTitle("Replace draft?").setMessage("Reading from the band will replace your unsaved tile choices.")
            .setPositiveButton("Read") { _, _ -> run(false) }.setNegativeButton(R.string.cancel, null).show()
    }

    private fun busyElsewhere() = SyncRunner.isRunning() || MapJob.phase == MapJob.Phase.SENDING || PosProbeJob.running || BandLink.busyForRequests

    private fun run(write: Boolean) {
        if (working) return
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); setStatus(act.getString(R.string.tiles_allow_nearby), false); return
        }
        if (busyElsewhere()) { setStatus(BandLink.busyText(act.getString(R.string.map_send_busy)), true); return }
        val toWrite = selection.toList()
        if (!BandUiJobs.begin("Tiles", act.getString(if (write) R.string.tiles_saving else R.string.tiles_reading))) return
        try {
            Execution.worker.execute {
                val outcome = runCatching {
                    BandLink.use(act.applicationContext, who = "Tiles") { files ->
                        if (write) { BandInstall.writeTilesCfg(files, BandInstall.encodeTilesCfg(toWrite)) { BandLink.reportProgress(InstallProgress.cfgPercent(it)) }; null }
                        else {
                            val table = BandInstall.list(files) { done -> BandLink.reportProgress(done * 85 / BandInstall.SLOTS) }
                            val cfg = TilesModel.readOrInitialize(
                                files,
                                toWrite,
                                BandLink.rangeCallback(85, 92),
                            ) { BandLink.reportProgress(92 + InstallProgress.cfgPercent(it) * 8 / 100) }
                            ReadResult(table, cfg)
                        }
                    }
                }
                act.runOnUiThread {
                    outcome.onSuccess { r ->
                        if (write) { dirty = false; prefs.edit().putBoolean("dirty", false).apply(); BandUiJobs.finish(act.getString(R.string.tiles_saved), false, true) }
                        else {
                            val (table, cfg) = (r as ReadResult).let { it.table to it.cfg }
                            BandUiJobs.appTable = table
                            DesyncStore.clear(act.applicationContext, BandSection.TILES); DesyncStore.clear(act.applicationContext, BandSection.APPS)      // the config and all 16 slots were just read in full
                            // The 16 slots were just read in full: keep them for the Band apps card, which would otherwise read them again.
                            runCatching { BandAppsCache.save(act.applicationContext, table, System.currentTimeMillis()) }
                            names = table.map { it?.name }; selection = cfg.first; dirty = false; prefs.edit().putBoolean("dirty", false).apply(); remember()
                            BandUiJobs.finish(act.getString(if (cfg.second) R.string.tiles_read_defaults else R.string.tiles_read_done, names.count { it != null }))
                            if (cfg.second) ui.failureDialog("No tile settings found", "The band has no tile settings, so yours were written to it. If you expected the band to have its own, read again before changing anything.")
                        }
                    }.onFailure {
                        // A write that stopped after it started leaves the file on the band in an unknown state (the read-back is the check).
                        if (it is BandInstall.WriteFailed) DesyncStore.flag(act.applicationContext, BandSection.TILES, "saving to the band stopped part-way: ${it.message}")
                        BandUiJobs.finish(errorText(it), true, write)
                        ui.failureDialog(if (write) "Tiles not saved" else "Tiles not read", "tiles", it, write, retry = { run(write) }, readFromBand = { run(false) }, overwrite = { run(true) })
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
