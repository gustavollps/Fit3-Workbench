package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.pm.PackageManager
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ImageView
import android.widget.ScrollView
import android.widget.TextView

/** Draft grid for Home controls. Saving writes one bounded file and verifies the read-back. */
class HomeLayoutCard(private val act: Activity, private val ui: Ui, private val onChanged: () -> Unit = {}) : BandUiJobs.Listener {
    companion object {
        /** The exact artwork used by Home controls on the band, with an optional duplicate badge. */
        fun sceneIcon(activity: Activity, ui: Ui, iconId: Int, number: Int = 0): View = FrameLayout(activity).apply {
            addView(ImageView(activity).apply {
                scaleType = ImageView.ScaleType.FIT_CENTER
                importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
                BandVisuals.sceneIcon(this, iconId)
            }, FrameLayout.LayoutParams(-1, -1))
            if (number > 0) addView(ui.text(number.toString(), 10f, ui.accentText, true), FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.END))
        }
        fun load(context: Context): List<HomeLayoutModel.Cell> {
            val p = context.getSharedPreferences("home_layout", Context.MODE_PRIVATE)
            return HomeLayoutModel.loadString(p.getString("layout", null)) ?: HomeLayoutModel.default
        }
        fun labels(context: Context): Map<Int, String> {
            return HomeSceneRegistry(context).entries().filter { it.command != 0 }.associate {
                it.command to HomeSceneRegistry(context).display(it)
            }
        }
    }
    private val registry = HomeSceneRegistry(act)
    private val prefs = act.getSharedPreferences("home_layout", Context.MODE_PRIVATE)
    private var cells = load(act)
    private var dirty = prefs.getBoolean("dirty", false)
    private val buttons = ArrayList<LinearLayout>()
    private lateinit var grid: LinearLayout
    private lateinit var status: TextView
    private lateinit var draft: TextView
    private lateinit var read: Button
    private lateinit var save: Button
    private var revision = BandUiJobs.revision
    private val working get() = BandUiJobs.running
    private fun remember() {
        prefs.edit().putString("layout", HomeLayoutModel.saveString(cells)).putBoolean("dirty", dirty).apply()
        onChanged()
    }
    override fun bandJobChanged() {
        if (!::status.isInitialized || act.isFinishing || act.isDestroyed) return
        if (!working && BandUiJobs.owner == "Home controls") {
            cells = load(act); dirty = prefs.getBoolean("dirty", false)
        }
        if (BandUiJobs.owner == "Home controls") {
            val fresh = revision != BandUiJobs.revision; revision = BandUiJobs.revision
            ui.bandResult(save, status, BandUiJobs.message, if (working) Ui.Outcome.PENDING else if (BandUiJobs.error) Ui.Outcome.FAIL else if (BandUiJobs.command) Ui.Outcome.OK else Ui.Outcome.PENDING, fresh && BandUiJobs.command)
        }
        render()
    }
    fun build(): View {
        BandUiJobs.observe(this); status = ui.status(); buttons.clear()
        grid = ui.column().apply {
            background = android.graphics.drawable.GradientDrawable().apply { setColor(0xFF090909.toInt()); setStroke(ui.dp(5), 0xFF444444.toInt()); cornerRadius = ui.dp(23).toFloat() }
            setPadding(ui.dp(12), ui.dp(12), ui.dp(12), ui.dp(12)); clipChildren = false
        }
        draft = ui.muted("").apply { gravity = Gravity.CENTER }
        read = ui.secondary("Read from band") { confirmRead() }
        save = ui.primary("Save to band") { run(true) }
        val page = ui.column().apply { gravity = Gravity.CENTER_HORIZONTAL; clipChildren = false }
        page.addView(ui.muted("Tap + to add a button, or tap a button to change or remove it. Hold and drag to reorder. Each button keeps its assigned scene when moved."))
        page.addView(grid, LinearLayout.LayoutParams(ui.dp(190), -2).apply { topMargin = ui.dp(14) })
        page.addView(draft); page.addView(ui.row(read, save)); page.addView(status)
        bandJobChanged()
        return ui.card(page)
    }
    fun reload() {
        cells = load(act); dirty = prefs.getBoolean("dirty", false); render()
    }
    fun render() {
        if (!::read.isInitialized) return
        val labels = labels(act)
        val occupied = cells.indices.filter { cells[it] != HomeLayoutModel.empty }
        val positions = occupied + listOfNotNull(cells.indexOfFirst { it == HomeLayoutModel.empty }.takeIf { it >= 0 })
        grid.removeAllViews(); buttons.clear()
        positions.chunked(2).forEach { row ->
            val line = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; clipChildren = false }
            row.forEach { index ->
                val cell = cells[index]
                val button = ui.column().apply { gravity = Gravity.CENTER; setBackgroundResource(R.drawable.bg_cell); setPadding(ui.dp(2), ui.dp(2), ui.dp(2), ui.dp(2)) }
                if (cell == HomeLayoutModel.empty) {
                    button.addView(ui.text("＋", 22f)); button.contentDescription = "Add button"
                } else {
                    val number = registry.entries().firstOrNull { it.command == cell.command && registry.customName(it.command) == null && it.icon != HomeLayoutModel.GENERIC }?.number?.takeIf { it > 1 } ?: 0
                    button.addView(sceneIcon(act, ui, cell.icon, number), LinearLayout.LayoutParams(ui.dp(40), ui.dp(33)))
                    button.addView(ui.text(labels[cell.command] ?: "", 9f).apply { gravity = Gravity.CENTER; maxLines = 1 })
                    button.contentDescription = "Edit ${labels[cell.command]}, position ${index + 1}"
                }
                button.isEnabled = !working; button.alpha = if (working) .5f else 1f
                buttons.add(button); line.addView(button, LinearLayout.LayoutParams(0, ui.dp(62), 1f).apply { setMargins(ui.dp(2), ui.dp(2), ui.dp(2), ui.dp(2)) })
            }
            if (row.size == 1) line.addView(View(act), LinearLayout.LayoutParams(0, ui.dp(62), 1f).apply { setMargins(ui.dp(2), ui.dp(2), ui.dp(2), ui.dp(2)) })
            grid.addView(line)
        }
        ReorderGroup(buttons.toList(), { !working }, { cells[positions[it]] != HomeLayoutModel.empty }, { choose(positions[it]) }, { order ->
            val ordered = order.map { cells[positions[it]] }.filter { it != HomeLayoutModel.empty }
            cells = ordered + List(HomeLayoutModel.COUNT - ordered.size) { HomeLayoutModel.empty }
            dirty = true; remember(); render()
        }, ui::dp).install()
        draft.text = if (dirty) "Changes not yet saved to band" else "No pending changes"
        listOf(read, save).forEach { ui.enable(it, !working) }
    }
    private fun choose(index: Int) {
        val old = cells[index]
        val list = ui.column().apply { setPadding(ui.dp(20), ui.dp(4), ui.dp(20), ui.dp(8)) }
        val dialog = AppDialog.Builder(act).setTitle("Button ${index + 1}").setView(ScrollView(act).apply { addView(list) }).setNegativeButton(R.string.cancel, null).create()
        fun change(cell: HomeLayoutModel.Cell) {
            val changed = cells.toMutableList().also { it[index] = cell }.filter { it != HomeLayoutModel.empty }
            cells = changed + List(HomeLayoutModel.COUNT - changed.size) { HomeLayoutModel.empty }
            dirty = true; remember(); render(); dialog.dismiss()
        }
        if (old != HomeLayoutModel.empty) list.addView(ui.secondary("Remove button") { change(HomeLayoutModel.empty) })
        list.addView(ui.muted("Choose a room. Removing a button keeps its scene in settings."))
        val used = cells.filter { it != HomeLayoutModel.empty }.map { it.command }.toSet()
        fun row(icon: Int, name: String, number: Int = 0, action: () -> Unit) {
            list.addView(LinearLayout(act).apply {
                orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
                setBackgroundResource(R.drawable.bg_row); setPadding(ui.dp(8), ui.dp(8), ui.dp(8), ui.dp(8))
                addView(sceneIcon(act, ui, icon, number), LinearLayout.LayoutParams(ui.dp(54), ui.dp(38)))
                addView(ui.text(name, 15f), LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = ui.dp(12) })
                contentDescription = name; isClickable = true; setOnClickListener { action() }
            }, LinearLayout.LayoutParams(-1, -2))
        }
        fun unavailable() {
            ui.setStatus(status, "No scene slots are available. Save the layout to the band or remove a duplicate scene in settings.", true)
            dialog.dismiss()
        }
        val entries = registry.entries()
        HomeLayoutModel.iconNames.forEachIndexed { icon, name ->
            entries.filter { it.icon == icon && (it.command == 0 || it.command !in used) }.forEach { entry ->
                val number = entry.number.takeIf { it > 1 } ?: 0
                row(icon, registry.display(entry), if (registry.customName(entry.command) != null || icon == HomeLayoutModel.GENERIC) 0 else number) {
                    val selected = if (entry.command == 0) registry.forButton(icon, cells) else entry
                    if (selected == null) unavailable() else change(HomeLayoutModel.Cell(selected.command, icon))
                }
            }
            if (entries.any { it.icon == icon && it.command in used }) {
                row(icon, "Add another $name") {
                    val entry = registry.add(icon)
                    if (entry == null) unavailable() else change(HomeLayoutModel.Cell(entry.command, icon))
                }
            }
        }
        dialog.show()
    }
    private fun confirmRead() {
        if (!dirty) { run(false); return }
        AppDialog.Builder(act).setTitle("Replace draft?").setMessage("Reading from the band replaces your unsaved button layout.")
            .setPositiveButton("Read") { _, _ -> run(false) }.setNegativeButton(R.string.cancel, null).show()
    }
    private fun run(write: Boolean) {
        if (working) return
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); ui.setStatus(status, act.getString(R.string.tiles_allow_nearby)); return
        }
        if (SyncRunner.isRunning() || MapJob.phase == MapJob.Phase.SENDING || PosProbeJob.running || BandLink.busyForRequests) {
            ui.setStatus(status, BandLink.busyText(act.getString(R.string.map_send_busy)), true); return
        }
        val bytes = HomeLayoutModel.encodeBand(cells, registry.entries().associate { it.command to it.number }, registry.generic(), registry.names())
        if (!BandUiJobs.begin("Home controls", if (write) "Saving buttons…" else "Reading buttons…")) return
        try { Execution.worker.execute {
            val result = runCatching { BandLink.use(act.applicationContext, who = "Home controls") { files ->
                if (write) {
                    files.write(HomeLayoutModel.PATH, bytes, BandLink.rangeCallback(0, 50))
                    check(files.read(HomeLayoutModel.PATH, HomeLayoutModel.BAND_SIZE, BandLink.rangeCallback(50, 100))?.contentEquals(bytes) == true) { "Read-back did not match; save again." }
                    null
                } else files.readRetry(HomeLayoutModel.PATH, HomeLayoutModel.BAND_SIZE, BandLink.rangeCallback(0, 100))
            } }
            act.runOnUiThread {
                result.onSuccess { loaded ->
                    if (!write) {
                        val reconciled = runCatching {
                            val next = loaded?.let(HomeLayoutModel::decode) ?: HomeLayoutModel.default
                            registry.reconcile(next, loaded?.let { HomeLayoutModel.decodeGeneric(it, next) } ?: emptyMap(), loaded?.let { HomeLayoutModel.decodeNames(it, next) } ?: emptyMap())
                            next
                        }
                        if (reconciled.isFailure) {
                            val why = reconciled.exceptionOrNull()
                            BandUiJobs.finish(why?.message ?: "Could not read these buttons.", true)
                            ui.failureDialog("Buttons not read", "button layout", DamagedBandFile(why?.message ?: "undecodable", why), false, retry = { run(false) }, overwrite = { run(true) })
                            return@onSuccess
                        }
                        cells = reconciled.getOrThrow()
                    }
                    if (write) registry.bandSaved(cells)
                    dirty = false; remember()
                    BandUiJobs.finish(if (write) "Buttons saved and verified." else if (loaded == null) "No layout file was available; showing the default buttons." else "Buttons read from band.", false, write)
                    if (!write && loaded == null) ui.failureDialog("No button layout found", "The band has no button layout, so the default buttons are shown. If you expected your own, read again before saving: saving replaces what the band holds.")
                }.onFailure {
                    BandUiJobs.finish("Could not ${if (write) "save" else "read"} buttons: ${it.message ?: it.javaClass.simpleName}", true, write)
                    ui.failureDialog(if (write) "Buttons not saved" else "Buttons not read", "button layout", it, write, retry = { run(write) }, readFromBand = { run(false) })
                }
            }
        } } catch (_: java.util.concurrent.RejectedExecutionException) { BandUiJobs.finish(act.getString(R.string.busy), true) }
    }
}
