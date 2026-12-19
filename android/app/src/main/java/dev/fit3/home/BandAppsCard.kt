package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.view.View
import android.widget.*

/**
 * Settings card "Band apps": the .f3x files bundled in the APK (assets/f3x, see [BandApps]), installed on the band through the same code as
 * scripts/band-install ([BandInstall.install]: the slot with the same name, else the first free one, read back identical). Every action is one band
 * session labelled "Band apps" and ends by re-reading the 16 slots. With no free slot the user picks which installed app to replace.
 */
class BandAppsCard(private val act: Activity, private val ui: Ui) : BandUiJobs.Listener {
    companion object { const val PICK_CUSTOM = 46 }
    private var catalog = BandAppUpdates.load(act)
    private val index get() = catalog.index
    private var table: List<BandInstall.Slot?>? = null
    private var tableAt: Long? = null
    private val working get() = BandUiJobs.running
    private val buttons = ArrayList<Button>()
    private lateinit var status: TextView
    private lateinit var progressBar: UsageBar
    private lateinit var read: Button
    private lateinit var content: LinearLayout
    private var selected: BandApps.Entry? = null
    private var dataSection: Ui.Collapsible? = null
    private var dataSectionApp: String? = null
    private val prefs = act.getSharedPreferences("bandapps", android.content.Context.MODE_PRIVATE)
    private var order: List<String> = prefs.getString("order", null)?.let { s -> runCatching { org.json.JSONArray(s).let { a -> List(a.length()) { a.getString(it) } } }.getOrNull() } ?: emptyList()
    private var orderDirty = prefs.getBoolean("orderDirty", false)
    private lateinit var saveOrder: Button
    private lateinit var orderNote: TextView

    override fun bandJobChanged() {
        if (!::status.isInitialized || act.isDestroyed || act.isFinishing) return
        val cache = BandAppsCache.load(act)
        table = BandUiJobs.appTable ?: cache?.table
        tableAt = cache?.takeIf { it.table == table }?.at
        progressBar.visibility = if (BandUiJobs.running && BandUiJobs.owner == "Band apps" && BandUiJobs.progress >= 0) View.VISIBLE else View.GONE
        if (progressBar.visibility == View.VISIBLE) progressBar.set(BandUiJobs.progress / 100.0, ui.color(R.color.band_ok))
        render()
        if (BandUiJobs.owner == "Band apps") showResult()
        showRestartWhenVisible()
        if (!BandUiJobs.running && BandUiJobs.replacement != null) status.post {
            if (status.isAttachedToWindow && !act.isDestroyed && !act.isFinishing) BandUiJobs.replacement?.let { (entry, slots) ->
                BandUiJobs.replacement = null; chooseReplacement(entry, slots)
            }
        }
    }

    /** A verified update can complete after the screen is left or the activity is recreated. Keep the reminder until it can be shown. */
    private fun showRestartWhenVisible() {
        if (prefs.getString("restart_app", null) == null) return
        status.post {
            if (!status.isShown || act.isDestroyed || act.isFinishing) return@post
            val name = prefs.getString("restart_app", null) ?: return@post
            val dialog = AppDialog.Builder(act)
                .setTitle(R.string.bandapps_restart_title)
                .setMessage(act.getString(R.string.bandapps_restart_message, name))
                .setPositiveButton(R.string.bandapps_restart_ok, null)
                .create()
            dialog.show()
            prefs.edit().remove("restart_app").apply()
        }
    }

    private var seenRevision = BandUiJobs.revision
    private var actionKey: String? = null
    private var mainButton: Button? = null
    private var opusCodecButton: Button? = null
    private var uninstallButton: Button? = null
    private var uninstallSlot = -1
    private val rowButtons = HashMap<Int, Button>()

    /** The button that started the last install / update / reinstall / remove, if it is on screen now. */
    private fun actionButton(): Button? = when (val k = actionKey) {
        "main" -> mainButton
        "opuscodec" -> opusCodecButton
        "order" -> if (::saveOrder.isInitialized) saveOrder else null
        "mkdir" -> null
        null -> null
        else -> { val n = k.removePrefix("rm").toInt(); rowButtons[n] ?: uninstallButton.takeIf { uninstallSlot == n } }
    }

    /** The job's line; a finished install / remove glows the button that started it green or red once (status colour only if it is gone). */
    private fun showResult() {
        val outcome = when { BandUiJobs.running -> Ui.Outcome.PENDING; BandUiJobs.error -> Ui.Outcome.FAIL; BandUiJobs.command -> Ui.Outcome.OK; else -> Ui.Outcome.PENDING }
        val fresh = !BandUiJobs.running && BandUiJobs.command && seenRevision != BandUiJobs.revision
        if (!BandUiJobs.running) seenRevision = BandUiJobs.revision
        ui.bandResult(actionButton(), status, (if (BandUiJobs.running) BandUiJobs.queueText()?.let { "$it · " } else null).orEmpty() + BandUiJobs.message, outcome, fresh)
    }

    /** Told the selected app's name (null: back on the catalog) so the screen header can follow. */
    var onDetail: (String?) -> Unit = {}

    fun build(): View {
        seenRevision = BandUiJobs.revision
        BandUiJobs.observe(this)
        if (BandUiJobs.appTable == null) BandAppsCache.load(act)?.let { BandUiJobs.appTable = it.table; tableAt = it.at }
        if (tableAt == null) tableAt = BandAppsCache.load(act)?.at
        status = ui.status()
        progressBar = UsageBar(act, ui.color(R.color.surface_raised), 8).apply { visibility = View.GONE }
        val page = ui.column()
        page.addView(DesyncChip(act, ui, setOf(BandSection.APPS)).view)
        content = ui.column(); page.addView(content)
        read = ui.secondary(act.getString(R.string.bandapps_read)) { confirmRead() }
        saveOrder = ui.primary(act.getString(R.string.bandapps_order_save)) { saveOrderToBand() }
        orderNote = ui.muted("").apply { gravity = android.view.Gravity.CENTER }
        page.addView(status)
        page.addView(progressBar, LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(8) })
        if (index.problem != null) {
            setStatus(act.getString(if (index.problem == BandApps.Problem.MISSING) R.string.bandapps_no_index else R.string.bandapps_bad_index), true)
        } else bandJobChanged()
        return page
    }

    /** Called when the screen is shown or a job that holds the band link changes. */
    fun render() {
        if (!::read.isInitialized) return
        // Progress ticks of a running band job call render() often; re-parsing and re-hashing the update files each time blocked the UI thread.
        // The catalog only changes through the UI (which sets it) or between jobs, so reload only while idle.
        if (!BandUiJobs.running) catalog = BandAppUpdates.load(act)
        val entries = BandApps.visibleEntries(index, table)
        selected = selected?.let { old -> entries.firstOrNull { if (old.discoveredSlot != null) it.discoveredSlot == old.discoveredSlot && it.name == old.name else it.discoveredSlot == null && it.file == old.file } }
        if (index.problem != null) return
        val dataExpanded = selected?.name == dataSectionApp && dataSection?.expanded == true
        dataSection = null; dataSectionApp = null
        buttons.clear(); rowButtons.clear(); mainButton = null; opusCodecButton = null; uninstallButton = null; uninstallSlot = -1; content.removeAllViews(); (read.parent as? android.view.ViewGroup)?.removeView(read)
        val e = selected
        onDetail(e?.displayName)
        if (e == null) {
            val shown = BandApps.ordered(entries, order)
            content.addView(section(shown.filter { it.kind == BandApps.Kind.APP }, true))
            orderNote.text = act.getString(if (orderDirty) R.string.bandapps_order_unsaved else R.string.bandapps_order_hint)
            content.addView(orderNote.also { (it.parent as? android.view.ViewGroup)?.removeView(it) })
            content.addView(ui.row(read, saveOrder.also { (it.parent as? android.view.ViewGroup)?.removeView(it) }).apply { setPadding(0, ui.dp(10), 0, 0) })
            tableAt?.let { at -> content.addView(ui.muted(act.getString(R.string.bandapps_apps_checked, java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM, java.text.DateFormat.SHORT).format(java.util.Date(at))))) }
            val tests = shown.filter { it.kind == BandApps.Kind.TEST }
            if (tests.isNotEmpty()) content.addView(ui.collapsible(act.getString(R.string.bandapps_tests, tests.size), section(tests)).view)
            table?.let { t ->
                val box = ui.column()
                t.withIndex().filter { it.value?.name != null }.forEach { (n, slot) -> box.addView(installedRow(n, slot!!)) }
                if (t.none { it?.name != null }) box.addView(ui.muted(act.getString(R.string.bandapps_band_empty)))
                content.addView(ui.collapsible(act.getString(R.string.bandapps_installed), box).view)
            }
        } else {
            val st = BandApps.status(e, table)
            val icon = ImageView(act).apply { scaleType = ImageView.ScaleType.FIT_CENTER; contentDescription = e.name }
            val head = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; gravity = android.view.Gravity.CENTER_VERTICAL }
            if (showIcon(icon, e)) head.addView(icon, LinearLayout.LayoutParams(ui.dp(64), ui.dp(64)))
            head.addView(View(act), LinearLayout.LayoutParams(0, 1, 1f)); head.addView(ui.chip(if (e.discoveredSlot != null) "Slot ${e.discoveredSlot}" else statusLabel(st)))
            content.addView(head)
            val image = ImageView(act).apply { layoutParams = LinearLayout.LayoutParams(-1, ui.dp(235)).apply { topMargin = ui.dp(12); bottomMargin = ui.dp(12) }; scaleType = ImageView.ScaleType.FIT_CENTER; contentDescription = "${e.name} app screen preview" }
            if (e.discoveredSlot == null && BandVisuals.detailPreview(image, e.name)) content.addView(image)
            else content.addView(ui.card(ui.muted("No screen preview included for this app.")).apply { (layoutParams as LinearLayout.LayoutParams).bottomMargin = ui.dp(14) })
            content.addView(ui.body(if (e.discoveredSlot != null) "This installed copy is managed by its band slot; no installable copy is available here." else act.getString(R.string.bandapps_detail_body)))
            content.addView(facts(e, st))
            if (BandStorage.appDataPaths(e.name).isNotEmpty()) {
                content.addView(ui.secondary(act.getString(R.string.bandapps_measure_storage)) { measureStorage(e) }.also { buttons += it })
                val section = ui.sectionCollapsible(act.getString(R.string.bandapps_data_section), appData(e.name))
                section.expand(dataExpanded)
                dataSection = section; dataSectionApp = e.name
                content.addView(ui.sectionCard(section))
            }
            val unavailable = e.discoveredSlot != null || !catalog.hasBytes(e)
            if (unavailable && e.discoveredSlot == null) content.addView(ui.muted(act.getString(R.string.bandapps_not_bundled)))
            val main = if (unavailable && st.state != BandApps.State.NOT_READ) null else when (st.state) {
                BandApps.State.NOT_READ -> read
                BandApps.State.CURRENT -> ui.primary(act.getString(R.string.bandapps_reinstall)) { install(e, null, false) }
                BandApps.State.DIFFERENT -> ui.primary(act.getString(R.string.bandapps_update)) { install(e, null, false) }
                BandApps.State.NOT_INSTALLED -> ui.primary(act.getString(R.string.bandapps_install)) { install(e, null, false) }
            }
            if (main === read) { read.setBackgroundResource(R.drawable.bg_button_primary); read.setTextColor(ui.onAccent) } else if (main != null) { buttons += main; mainButton = main }
            val confirm = st.slot?.let { slot -> ui.confirm(act.getString(R.string.bandapps_remove_title, e.name), act.getString(R.string.bandapps_remove_message), act.getString(R.string.bandapps_remove)) { removeSlot(slot) } }
            val uninstall = confirm?.let { box -> ui.secondary(act.getString(R.string.bandapps_remove)) { box.visibility = View.VISIBLE }.also { buttons += it; uninstallButton = it; uninstallSlot = st.slot ?: -1 } }
            val buttonsRow = listOfNotNull(main, uninstall)
            if (buttonsRow.isNotEmpty()) content.addView(ui.row(*buttonsRow.toTypedArray()))
            confirm?.let { content.addView(it) }
            if (e.discoveredSlot == null && e.file == "music_app.f3x") addOpusCodecSection()
        }
        if (e == null) { read.setBackgroundResource(R.drawable.bg_button_secondary); read.setTextColor(ui.color(R.color.text)) }
        (buttons + read).forEach { ui.enable(it, !working || it === mainButton || it === uninstallButton) }
        if (e == null) ui.enable(saveOrder, !working && orderDirty)
    }

    /** Opens the detail (install) page of the catalog app called [name] the next time the screen renders; false if the catalog has none. */
    fun select(name: String): Boolean {
        val e = BandApps.visibleEntries(index, table).firstOrNull { it.name == name && it.discoveredSlot == null } ?: return false
        selected = e; return true
    }

    fun back(): Boolean {
        if (selected == null) return false
        selected = null; render(); return true
    }

    private fun statusLabel(st: BandApps.Status): String = when (st.state) {
        BandApps.State.NOT_READ -> act.getString(R.string.bandapps_state_unknown)
        BandApps.State.NOT_INSTALLED -> act.getString(R.string.bandapps_state_none)
        BandApps.State.CURRENT -> act.getString(R.string.bandapps_state_current)
        BandApps.State.DIFFERENT -> act.getString(R.string.bandapps_state_different)
    }

    private fun isInstalled(e: BandApps.Entry) = BandApps.status(e, table).state.let { it == BandApps.State.CURRENT || it == BandApps.State.DIFFERENT }

    /** [shown] is in the user's order. Before the band is read: one group. After: the installed apps (draggable, the band's order) and, 3x further down, the others in catalog order. */
    private fun section(shown: List<BandApps.Entry>, addCustom: Boolean = false): View {
        val box = ui.column()
        if (table == null) { box.addView(grid(shown, true, ui.dp(13))); if (addCustom) box.addView(grid(emptyList(), false, ui.dp(30), true)); return box }
        val installed = shown.filter { isInstalled(it) }
        val rest = index.entries.filter { e -> e.kind == shown.firstOrNull()?.kind && shown.any { it === e } && !isInstalled(e) }
        if (installed.isNotEmpty()) box.addView(grid(installed, true, ui.dp(13)))
        if (rest.isNotEmpty() || addCustom) box.addView(grid(rest, false, if (installed.isEmpty()) ui.dp(13) else ui.dp(30), addCustom))
        return box
    }

    /** Rows of three. [reorder]: hold an app and drag it; the others slide aside live (see [ReorderGroup]); the new order waits for Save order. [gap]: space above the first row. */
    private fun grid(entries: List<BandApps.Entry>, reorder: Boolean, gap: Int, addCustom: Boolean = false): View {
        val grid = ui.column().apply { setPadding(0, 0, 0, 0) }
        val views = entries.map { catalogItem(it) }
        val displayed = if (addCustom) views + addCustomCard() else views
        displayed.chunked(3).forEachIndexed { r, group ->
            val line = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL }
            group.forEachIndexed { i, v -> line.addView(v, LinearLayout.LayoutParams(0, -2, 1f).apply { if (i > 0) marginStart = ui.dp(10); topMargin = if (r == 0) gap else ui.dp(10) }) }
            repeat(3 - group.size) { line.addView(View(act), LinearLayout.LayoutParams(0, 1, 1f).apply { marginStart = ui.dp(10) }) }
            grid.addView(line)
        }
        if (reorder) ReorderGroup(views, { !working }, { true }, { i -> selected = entries[i]; render() }, { perm ->
            val names = entries.map { it.name }
            order = BandApps.reorderGroup(BandApps.ordered(BandApps.visibleEntries(index, table), order).map { it.name }, names, perm.map { names[it] }); orderDirty = true
            prefs.edit().putString("order", org.json.JSONArray(order).toString()).putBoolean("orderDirty", true).apply()
            render()
        }, ui::dp).install()
        else views.forEachIndexed { i, v -> v.setOnClickListener { if (!working) { selected = entries[i]; render() } } }
        return grid
    }

    private fun catalogItem(e: BandApps.Entry): View {
        val item = ui.column().apply { gravity = android.view.Gravity.CENTER_HORIZONTAL; setPadding(ui.dp(6), ui.dp(14), ui.dp(6), ui.dp(14)); setBackgroundResource(R.drawable.bg_app); minimumHeight = ui.dp(115) }
        val icon = ImageView(act).apply { scaleType = ImageView.ScaleType.FIT_CENTER; contentDescription = e.name }
        if (showIcon(icon, e)) item.addView(icon, LinearLayout.LayoutParams(ui.dp(49), ui.dp(49)).apply { bottomMargin = ui.dp(8) }) else if (e.discoveredSlot == null) item.addView(ui.text(e.name.take(1), 30f, bold = true))
        item.addView(ui.text(e.displayName, 12f).apply { gravity = android.view.Gravity.CENTER; maxLines = 2 })
        val st = BandApps.status(e, table)
        item.addView(ui.text(if (e.discoveredSlot != null) "Installed · slot ${e.discoveredSlot}" else statusLabel(st), 11f, ui.color(R.color.text_secondary)).apply { gravity = android.view.Gravity.CENTER; maxLines = 2; setPadding(0, ui.dp(4), 0, 0) })
        versionLine(e, st)?.let { v -> item.addView(ui.text(v, 10f, ui.color(R.color.text_secondary)).apply { gravity = android.view.Gravity.CENTER; maxLines = 1; setPadding(0, ui.dp(2), 0, 0) }) }
        item.isEnabled = !working; item.alpha = if (working) .5f else 1f
        return item
    }

    private fun addCustomCard(): View = ui.column().apply {
        gravity = android.view.Gravity.CENTER_HORIZONTAL
        setPadding(ui.dp(6), ui.dp(14), ui.dp(6), ui.dp(14)); setBackgroundResource(R.drawable.bg_app); minimumHeight = ui.dp(115)
        addView(ui.text("+", 36f).apply { gravity = android.view.Gravity.CENTER })
        addView(ui.text("Add custom app from a .f3x", 12f).apply { gravity = android.view.Gravity.CENTER })
        isEnabled = !working; alpha = if (working) .5f else 1f
        setOnClickListener {
            if (!working) try {
                act.startActivityForResult(android.content.Intent(android.content.Intent.ACTION_OPEN_DOCUMENT).apply {
                    addCategory(android.content.Intent.CATEGORY_OPENABLE); type = "*/*"
                }, PICK_CUSTOM)
            } catch (_: android.content.ActivityNotFoundException) { setStatus("No file picker available", true) }
        }
    }

    fun onCustomAppPicked(uri: android.net.Uri) {
        if (working) return
        val result = runCatching {
            val data = act.contentResolver.openInputStream(uri)?.use { input ->
                val buffer = ByteArray(BandAppUpdates.MAX_APP + 1); var used = 0
                while (used < buffer.size) { val n = input.read(buffer, used, buffer.size - used); if (n <= 0) break; used += n }
                buffer.copyOf(used)
            }
                ?: error("Could not open the file")
            require(data.size in 1..BandAppUpdates.MAX_APP) { "App must be at most 64 KiB" }
            data to F3x.parse(data)
        }
        val (data, app) = result.getOrElse { setStatus("Could not import app: ${it.message}", true); return }
        val fields = ui.column().apply { setPadding(ui.dp(24), 0, ui.dp(24), 0) }
        val label = EditText(act).apply { hint = "Name"; setText(app.name); setSingleLine() }
        val version = EditText(act).apply { hint = "Version"; setSingleLine() }
        fields.addView(label); fields.addView(version)
        fields.addView(ui.muted("Band app identity: ${app.name}"))
        val dialog = AppDialog.Builder(act).setTitle("Add custom app").setView(fields)
            .setPositiveButton("Add and install", null).setNegativeButton(R.string.cancel, null).create()
        dialog.setOnShowListener {
            dialog.getButton(AppDialog.BUTTON_POSITIVE).setOnClickListener {
                fun save() {
                    val saved = runCatching { BandAppUpdates.serialized {
                        CustomBandApps.publish(java.io.File(act.filesDir, CustomBandApps.DIR), BandAppUpdates.load(act).index,
                            data, label.text.toString(), version.text.toString())
                    } }
                    saved.onSuccess { entry -> dialog.dismiss(); catalog = BandAppUpdates.load(act); selected = entry; render(); install(entry, null, false) }
                        .onFailure { android.widget.Toast.makeText(act, it.message ?: "Could not save app", android.widget.Toast.LENGTH_LONG).show() }
                }
                val current = BandAppUpdates.load(act).index.entries.firstOrNull { it.name == app.name }
                if (current != null && current.customLabel == null) {
                    val detail = if (current.version.isEmpty()) "" else if (current.version == version.text.toString().trim()) " The version matches (${current.version})." else " The existing version is ${current.version}."
                    AppDialog.Builder(act).setTitle("App already in companion")
                        .setMessage("${current.displayName} is already in the companion.$detail Use its existing card to install or update it.")
                        .setPositiveButton("OK", null).show()
                } else if (current != null) {
                    val sameVersion = current.version == version.text.toString().trim()
                    val sameFile = current.sha256 == BandInstall.sha256(data)
                    val detail = if (sameVersion) "The version matches (${current.version})." else "The existing version is ${current.version}."
                    val bytes = if (sameFile) "The selected file is identical." else "The selected file has different contents."
                    AppDialog.Builder(act).setTitle("App already in companion")
                        .setMessage("${current.displayName} is already in the companion. $detail $bytes Replacing it will update its saved copy and install it on the band.")
                        .setPositiveButton("Replace") { _, _ -> save() }.setNegativeButton(R.string.cancel, null).show()
                } else save()
            }
        }
        dialog.show()
    }

    /** The packaged illustration of a known app, else the icon inside the bundled .f3x (every app has one, so test apps get theirs too). */
    private fun showIcon(icon: ImageView, e: BandApps.Entry): Boolean {
        if (e.discoveredSlot != null || e.customLabel != null) return false
        if (BandVisuals.appIcon(icon, e.name)) return true
        val bmp = BandIcons.bitmap(act, e, catalog) ?: return false
        icon.setImageBitmap(bmp); return true
    }

    /** "v1.2" for the bundled build; for an installed app of other bytes "v1.1 → v1.2" (an update), or "other build → v1.2" when its bytes are not a known build. */
    private fun versionLine(e: BandApps.Entry, st: BandApps.Status): String? {
        if (e.version.isEmpty()) return null
        if (st.state != BandApps.State.DIFFERENT) return "v${e.version}"
        val on = index.versionOf(e.name, table?.getOrNull(st.slot ?: -1)?.sha256)
        return "${on?.let { "v$it" } ?: act.getString(R.string.bandapps_other_build)} → v${e.version}"
    }

    /** The detail screen's facts: bundled and installed version, and the storage the app takes on the band (with its share of the user storage when measured). */
    private fun facts(e: BandApps.Entry, st: BandApps.Status): View {
        fun row(label: String, value: String) = ui.titleRow(ui.muted(label), null, ui.text(value, 14f)).apply { setPadding(0, ui.dp(4), 0, ui.dp(4)) }
        val installed = table?.getOrNull(st.slot ?: -1)
        val onBand = when (st.state) {
            BandApps.State.NOT_READ -> act.getString(R.string.bandapps_state_unknown)
            BandApps.State.NOT_INSTALLED -> act.getString(R.string.bandapps_state_none)
            else -> index.versionOf(e.name, installed?.sha256)?.let { "v$it" } ?: if (e.discoveredSlot != null) act.getString(R.string.bandapps_state_unknown) else act.getString(R.string.bandapps_other_build)
        }
        val saved = listOfNotNull(BandStorageStore.load(act), BandStorageStore.loadApp(act, e.name)).maxByOrNull { it.second }
        val data = saved?.first?.appDataBytes(e.name)
        val known = saved?.first?.appDataKnownBytes(e.name) ?: 0L
        val size = when {
            st.state == BandApps.State.NOT_READ -> act.getString(R.string.bandapps_state_unknown)
            data == null && saved == null -> act.getString(R.string.bandapps_storage_needs_check)
            data == null -> act.getString(R.string.bandapps_storage_at_least, BandSpace.size((installed?.size ?: 0).toLong() + known))
            else -> BandSpace.size((installed?.size ?: 0).toLong() + data)
        }
        val dataNote = if (saved != null && data == null) act.getString(R.string.bandapps_storage_incomplete) else if (data == null || st.state == BandApps.State.NOT_READ) act.getString(R.string.bandapps_storage_check_hint) else act.getString(
            R.string.bandapps_storage_breakdown, BandSpace.size((installed?.size ?: 0).toLong()), BandSpace.size(data),
            java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM, java.text.DateFormat.SHORT).format(java.util.Date(saved!!.second)))
        return ui.card(
            *listOfNotNull(
                e.version.takeIf { it.isNotEmpty() }?.let { row(act.getString(R.string.bandapps_version_bundled), "v$it") },
                row(act.getString(R.string.bandapps_version_band), onBand),
                tableAt?.let { ui.muted(act.getString(R.string.bandapps_apps_checked, java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM, java.text.DateFormat.SHORT).format(java.util.Date(it)))).apply { textSize = 12f } },
                row(act.getString(R.string.bandapps_size), size),
                ui.muted(dataNote).apply { textSize = 12f },
            ).toTypedArray()
        ).apply { (layoutParams as LinearLayout.LayoutParams).apply { topMargin = ui.dp(12); bottomMargin = ui.dp(4) } }
    }

    /** Display only the explicit per-app read, whose bounded previews are cached separately. */
    private fun appData(name: String): View {
        val box = ui.column().apply { setPadding(0, ui.dp(8), 0, ui.dp(8)) }
        val snapshot = BandStorageStore.loadApp(act, name)
        if (snapshot == null) {
            box.addView(ui.muted(act.getString(R.string.bandapps_data_unread)))
            return box
        }
        val date = java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM, java.text.DateFormat.SHORT).format(java.util.Date(snapshot.second))
        box.addView(ui.muted(act.getString(R.string.bandapps_data_checked, date)))
        val entries = snapshot.first.entries.associateBy { it.known.path }
        for (path in BandStorage.appDataPaths(name)) {
            val e = entries[path]
            val value = when (e?.state) {
                BandStorage.State.PRESENT -> BandSpace.size(e.size.toLong())
                BandStorage.State.MISSING -> act.getString(R.string.bandapps_data_missing)
                BandStorage.State.OVER_LIMIT -> act.getString(R.string.bandapps_data_over_limit)
                else -> act.getString(R.string.bandapps_state_unknown)
            }
            box.addView(ui.text("${e?.known?.label ?: path} · $value", 14f).apply { setPadding(0, ui.dp(10), 0, 0) })
            box.addView(ui.muted(path).apply { textSize = 11f })
            e?.preview?.takeIf { it.isNotEmpty() }?.let { preview ->
                val kind = if (path.endsWith(".txt")) R.string.bandapps_data_text_preview else R.string.bandapps_data_hex_preview
                box.addView(ui.muted(act.getString(kind, preview)).apply { textSize = 12f; typeface = android.graphics.Typeface.MONOSPACE; setTextIsSelectable(true) })
            }
        }
        return box
    }

    private fun installedRow(slot: Int, s: BandInstall.Slot): View {
        val b = ui.secondary(act.getString(R.string.bandapps_remove)) { confirmRemove(slot, s.name!!) }.apply { (layoutParams as LinearLayout.LayoutParams).topMargin = 0 }
        buttons += b; rowButtons[slot] = b
        val v = index.versionOf(s.name!!, s.sha256)?.let { " · v$it" } ?: ""
        return ui.titleRow(ui.text(act.getString(R.string.bandapps_slot_line, slot, s.name, formatSize(s.size)) + v, 14f), null, b).apply { setPadding(0, ui.dp(10), 0, 0) }
    }

    private fun formatSize(n: Int) = if (n >= 1024) "%.1f KB".format(n / 1024.0) else "$n B"

    private fun confirmRemove(slot: Int, name: String) {
        AppDialog.Builder(act).setTitle(act.getString(R.string.bandapps_remove_title, name))
            .setMessage(act.getString(R.string.bandapps_remove_message))
            .setPositiveButton(R.string.bandapps_remove) { _, _ -> removeSlot(slot) }.setNegativeButton(R.string.cancel, null).show()
    }

    /** No free slot: pick an installed app to overwrite, then confirm by name. */
    private fun chooseReplacement(e: BandApps.Entry, t: List<BandInstall.Slot?>) {
        val slots = t.withIndex().filter { it.value?.name != null }.map { it.index }
        val labels = slots.map { act.getString(R.string.bandapps_slot_line, it, t[it]!!.name, formatSize(t[it]!!.size)) }.toTypedArray()
        AppDialog.Builder(act).setTitle(act.getString(R.string.bandapps_full_title, e.name))
            .setItems(labels) { _, which ->
                val slot = slots[which]; val old = t[slot]!!.name!!
                AppDialog.Builder(act).setTitle(act.getString(R.string.bandapps_replace_title, old))
                    .setMessage(act.getString(R.string.bandapps_replace_message, old, slot, e.name))
                    .setPositiveButton(R.string.bandapps_replace) { _, _ -> install(e, slot, true) }.setNegativeButton(R.string.cancel, null).show()
            }.setNegativeButton(R.string.cancel, null).show()
    }

    private fun busyElsewhere() = SyncRunner.isRunning() || MapJob.phase == MapJob.Phase.SENDING || PosProbeJob.running || BandLink.busyForRequests

    private fun confirmRead() {
        if (!orderDirty) { readBand(); return }
        AppDialog.Builder(act).setTitle(R.string.bandapps_order_replace_title).setMessage(R.string.bandapps_order_replace_message)
            .setPositiveButton(R.string.bandapps_read) { _, _ -> readBand() }.setNegativeButton(R.string.cancel, null).show()
    }

    /** Read only this app's bounded data files; preserve the separate full storage snapshot. */
    private fun measureStorage(e: BandApps.Entry) {
        val paths = BandStorage.appDataPaths(e.name)
        val existing = table
        start(act.getString(R.string.bandapps_storage_measuring), act.getString(R.string.bandapps_storage_measured), refreshTable = existing == null) { files ->
            val t = existing ?: BandInstall.list(files)
            val report = BandStorage.check({ path, limit -> files.read(path, limit) }, progress = { done, total ->
                BandLink.reportRange(0, 99, done, total)
                act.runOnUiThread { BandUiJobs.reportProgress(done * 100 / total, act.getString(R.string.storage_running_n, done, total)) }
            }, paths = paths)
            BandStorageStore.saveApp(act.applicationContext, e.name, report, System.currentTimeMillis())
            BandApps.Outcome(null, t)
        }
    }

    /** One session: the 16 slots and the band's own order (hub.ord; a band without the file lists apps by slot). */
    private fun readBand() = start(act.getString(R.string.bandapps_reading), act.getString(R.string.bandapps_read_done)) { files ->
        val t = BandInstall.list(files) { done -> BandLink.reportProgress(done * 95 / BandInstall.SLOTS) }
        val slots = BandInstall.decodeHubOrder(runCatching { files.read(BandInstall.HUB_ORDER, 64) }.getOrNull())
        BandApps.Outcome(null, t, read = true, hubSlots = slots)
    }

    /** One band session: read the slots, write hub.ord (the installed apps in the shown order, read back). The slots do not change, so they are not read again. */
    private fun saveOrderToBand() {
        val names = order
        start(act.getString(R.string.bandapps_order_saving), act.getString(R.string.bandapps_order_saved), key = "order") { files ->
            val t = BandInstall.list(files) { done -> BandLink.reportProgress(done * 80 / BandInstall.SLOTS) }
            BandInstall.writeHubOrder(files, BandApps.hubSlots(index, names, t))
            BandApps.Outcome(null, t)
        }
    }

    /** The table the screen shows, as a hint for one session's work: only with the time it was read, so the cache keeps that time ([BandApps.Outcome.fresh]). */
    private fun knownTable(): List<BandInstall.Slot?>? = table?.takeIf { tableAt != null && it.size == BandInstall.SLOTS && !DesyncStore.isFlagged(act.applicationContext, BandSection.APPS) }

    /** Installs and removals queue behind a running band job; "Action k of N" counts the actions of one batch. */
    private val queue = ArrayDeque<Triple<String, String, () -> Unit>>()
    private var batchDone = 0
    private var ownJob = false          // the running band job is one of this card's actions: only then does a queue behind it drain
    private var ownKey: String? = null

    private fun enqueue(key: String, label: String, run: () -> Unit) {
        if (working && !ownJob) { setStatus(BandLink.busyText(act.getString(R.string.map_send_busy)), true); return }
        if (!working && queue.isEmpty()) { batchDone = 0; ownJob = true; ownKey = key; BandUiJobs.setQueue(1, 1); run(); return }
        if (key == ownKey || queue.any { it.first == key }) { setStatus("Already queued: $label", false); return }
        queue.addLast(Triple(key, label, run))
        BandUiJobs.setQueue(batchDone + 1, batchDone + (if (working) 1 else 0) + queue.size)
        setStatus("Queued: $label (${queue.size} waiting)", false)
    }

    /** After an action ended: the next queued one starts (success), or the rest is dropped (failure) so nothing runs on a band in doubt. */
    private fun queueNext(ok: Boolean) {
        batchDone++; ownJob = false; ownKey = null
        if (ok && queue.isNotEmpty()) {
            val next = queue.removeFirst(); ownJob = true; ownKey = next.first
            BandUiJobs.setQueue(batchDone + 1, batchDone + 1 + queue.size)
            next.third(); return
        }
        val dropped = queue.size; queue.clear(); batchDone = 0; BandUiJobs.setQueue(0, 0)
        if (dropped > 0) setStatus("$dropped queued action(s) cancelled after the failure", true)
    }

    private fun removeSlot(slot: Int) = enqueue("rm$slot", "remove slot $slot") { removeSlotNow(slot) }

    private fun removeSlotNow(slot: Int) {
        val hint = knownTable()
        start(act.getString(R.string.bandapps_removing), act.getString(R.string.bandapps_removed, slot), key = "rm$slot") { files -> BandApps.removeAndList(files, slot, hint = hint) }
    }

    private fun install(e: BandApps.Entry, slot: Int?, force: Boolean) {
        if (e.name.contains("whatsapp", ignoreCase = true)) {
            AppDialog.Builder(act).setTitle(e.name).setMessage(R.string.bandapps_whatsapp_open_note)
                .setPositiveButton(android.R.string.ok) { _, _ -> installNow(e, slot, force) }.show()
        } else installNow(e, slot, force)
    }

    private fun installNow(e: BandApps.Entry, slot: Int?, force: Boolean) = enqueue("in${e.file}", "install ${e.name}") { installNowRun(e, slot, force) }

    private fun installNowRun(e: BandApps.Entry, slot: Int?, force: Boolean) {
        val hint = knownTable()
        start(act.getString(R.string.bandapps_installing, e.name, formatSize(e.size)), null, e, "main") { files ->
            // The lock covers only choosing and verifying the bytes. The band session below takes seconds to minutes, and its progress callbacks reach
            // BandAppsCard.render() on the main thread, which calls BandAppUpdates.load() and needs the same lock: holding it here froze the UI (ANR).
            val data = BandAppUpdates.serialized { BandAppUpdates.load(act).bytes(e, act.assets) }
            run {
                BandApps.installAndList(files, data, slot, force, hint = hint, reread = false, progress = { step ->
                    val text = when (step.phase) {
                        InstallProgress.Phase.CHECK -> act.getString(R.string.bandapps_step_check, e.name, step.done, step.total)
                        InstallProgress.Phase.WRITE -> act.getString(R.string.bandapps_step_write, e.name, formatSize(step.done), formatSize(step.total))
                        InstallProgress.Phase.VERIFY -> act.getString(R.string.bandapps_step_verify, e.name)
                        InstallProgress.Phase.REREAD -> act.getString(R.string.bandapps_step_reread, step.done, step.total)
                    }
                    val pct = InstallProgress.percent(step, scanning = slot == null, rereads = slot != null && hint == null)
                    BandLink.reportProgress(pct)
                    act.runOnUiThread { BandUiJobs.reportProgress(pct, text) }
                })
            }
        }
    }

    /** One band session on the worker; [done] is the success text (null: built from the install result). */
    private fun addOpusCodecSection() {
        val entry = BandLibs.loadBundled(act.assets)["opuscodec"]
        val box = ui.column()
        box.addView(ui.heading("Opus codec"))
        if (entry == null) {
            box.addView(ui.muted("Opus codec is not bundled in this APK."))
            content.addView(ui.card(box))
            return
        }
        val record = BandLibs.store(act.applicationContext).all()["opuscodec"]
        val state = BandLibs.bundleState(record, entry)
        val (note, label, primary) = when (state) {
            BandLibs.BundleState.MISSING -> Triple("Opus decoder: not installed from this phone (${entry.size / 1024} KiB).", "Install Opus codec", true)
            BandLibs.BundleState.UPDATE -> Triple("Opus decoder: update available in this APK (${entry.size / 1024} KiB).", "Update Opus codec", true)
            BandLibs.BundleState.INSTALLED -> Triple("Opus decoder: installed (${record!!.size / 1024} KiB).", "Reinstall Opus codec", false)
        }
        box.addView(ui.muted(note))
        val btn = if (primary) ui.primary(label) { installOpusCodec(entry) } else ui.secondary(label) { installOpusCodec(entry) }
        buttons += btn
        opusCodecButton = btn
        box.addView(btn, LinearLayout.LayoutParams(-1, ui.dp(44)).apply { topMargin = ui.dp(8) })
        content.addView(ui.card(box))
    }

    private fun installOpusCodec(entry: BandLibs.Bundled) {
        if (working) return
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); setStatus(act.getString(R.string.tiles_allow_nearby), false); return
        }
        if (busyElsewhere()) { setStatus(BandLink.busyText(act.getString(R.string.map_send_busy)), true); return }
        if (!BandUiJobs.begin("Band apps", "Installing Opus codec…")) return
        actionKey = "opuscodec"
        try {
            Execution.worker.execute {
                val result = runCatching {
                    val data = BandLibs.readBundledBytes(act.assets, entry)
                    BandLink.use(act.applicationContext, timeoutMs = 150_000, who = "Band apps") { files ->
                        BandLibs.push(
                            files,
                            "opuscodec",
                            data,
                            progress = { p -> act.runOnUiThread { BandUiJobs.reportProgress(p, "Installing Opus codec… $p%") } },
                            onVerified = { BandLibs.store(act.applicationContext).put(it) }
                        )
                    }
                    data.size
                }
                act.runOnUiThread {
                    result.onSuccess { size ->
                        BandUiJobs.finish("Opus codec installed ($size bytes). Restart the band if Music is running.", false, true)
                    }.onFailure { e ->
                        BandUiJobs.finish(errorText(e), true, true)
                    }
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) { BandUiJobs.finish(act.getString(R.string.busy), true) }
    }

    private fun start(busyText: String, done: String?, entry: BandApps.Entry? = null, key: String? = null, refreshTable: Boolean = true, work: (BandFiles) -> BandApps.Outcome) {
        if (working) return
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); setStatus(act.getString(R.string.tiles_allow_nearby), false); queueNext(false); return
        }
        if (busyElsewhere()) { setStatus(BandLink.busyText(act.getString(R.string.map_send_busy)), true); queueNext(false); return }
        if (!BandUiJobs.begin("Band apps", busyText)) return
        actionKey = key
        try {
            Execution.worker.execute {
                val outcome = runCatching { BandLink.use(act.applicationContext, timeoutMs = 150_000, who = "Band apps") { work(it) } }
                act.runOnUiThread {
                    outcome.onSuccess { r ->
                        table = r.table; BandUiJobs.appTable = r.table
                        // A table read in full is the truth and ends any doubt; a hinted one whose slot was not as cached puts the cached table in doubt.
                        if (r.fresh) DesyncStore.clear(act.applicationContext, BandSection.APPS)
                        else if (r.desync) DesyncStore.flag(act.applicationContext, BandSection.APPS, "a slot on the band was not as the phone remembered it")
                        // A table with only the changed slot read now keeps the time of the earlier reading.
                        if (refreshTable) { val at = if (r.fresh) System.currentTimeMillis() else tableAt; if (at != null) { runCatching { BandAppsCache.save(act.applicationContext, r.table, at) }; tableAt = at } }
                        if (r.read) { order = BandApps.orderFromBand(r.table, r.hubSlots); orderDirty = false; prefs.edit().putString("order", org.json.JSONArray(order).toString()).putBoolean("orderDirty", false).apply() }
                        if (key == "order") { orderDirty = false; prefs.edit().putBoolean("orderDirty", false).apply() }
                        val i = r.installed
                        if (i != null && ResidentUpdate.needsRestart(entry?.file, i.name, i.replaced))
                            prefs.edit().putString("restart_app", i.name).apply()
                        BandUiJobs.finish(if (i != null) act.getString(R.string.bandapps_installed_done, i.name + (entry?.version?.takeIf { it.isNotEmpty() }?.let { " v$it" } ?: ""), i.slot, i.replaced?.let { old -> if (old == i.name) act.getString(R.string.bandapps_updated) else act.getString(R.string.bandapps_replaced, old) } ?: "", formatSize(i.size))
                                  else done ?: "", false, key != null)
                        queueNext(true)
                    }.onFailure { e ->
                        val full = e as? BandInstall.NoFreeSlotException
                        if (e is BandFiles.HubFolderMissing) {
                            BandUiJobs.finish(act.getString(R.string.bandapps_mkdir_title), true, key != null); queueNext(false)
                            AppDialog.Builder(act).setTitle(R.string.bandapps_mkdir_title).setMessage(R.string.bandapps_mkdir_message)
                                .setPositiveButton(R.string.bandapps_mkdir_button) { _, _ -> createHubFolder() }.setNegativeButton(R.string.cancel, null).show()
                        } else
                        if (full != null && entry != null) { table = full.table; BandUiJobs.appTable = full.table; BandUiJobs.replacement = entry to full.table; BandUiJobs.finish(act.getString(R.string.bandapps_full_status)); queueNext(false) }
                        else {
                            // An install, removal or order save that failed after its write began leaves a slot or hub.ord in an unknown state.
                            if (e is BandInstall.WriteFailed) DesyncStore.flag(act.applicationContext, BandSection.APPS, "a write to the band stopped part-way")
                            BandUiJobs.finish(errorText(e), true, key != null); queueNext(false)
                            ui.failureDialog("Band apps action failed", "band apps", e, key != null)
                        }
                    }
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) { BandUiJobs.finish(act.getString(R.string.busy), true); queueNext(false) }
    }

    /** After the user confirmed the dialog: one session that sends the fixed MKDIR command and nothing else. */
    private fun createHubFolder() {
        val kept = table ?: List(BandInstall.SLOTS) { null }
        start(act.getString(R.string.bandapps_mkdir_busy), act.getString(R.string.bandapps_mkdir_done), key = "mkdir", refreshTable = false) { files ->
            files.createHubFolder()
            BandApps.Outcome(null, kept, fresh = false)
        }
    }

    private fun errorText(e: Throwable): String = when {
        e is LinkException && e.kind == SyncError.BAND_BUSY -> e.message ?: act.getString(R.string.busy)
        e is LinkException && e.kind == SyncError.BAND_ERROR -> act.getString(R.string.err_BAND_ERROR, e.message)
        e is LinkException -> act.getString(act.resources.getIdentifier("err_${e.kind.name}", "string", act.packageName).takeIf { it != 0 } ?: R.string.busy)
        else -> act.getString(R.string.err_BAND_ERROR, e.message ?: e.javaClass.simpleName)
    }

    private fun setStatus(text: String, error: Boolean) = ui.setStatus(status, text, error)
}
