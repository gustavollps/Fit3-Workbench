package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.view.Gravity
import android.view.View
import android.widget.ImageView
import android.widget.LinearLayout

/**
 * The "Reply keyboard" section of Settings: which installed app the "Write reply" row of the patched firmware opens, kept in /user/kbd.cfg.
 * The band cannot say which apps are keyboards, so every installed app is offered ([ReplyKeyboard.choices]: keyboard-named ones first), each with its
 * icon, version and slot. Choosing an app or None writes the file in one band session (user action only, never a background path); Check reads it and the
 * selected slot's header back; Read installed apps refreshes the slot table the list comes from (shared with the Band apps screen through [BandUiJobs]
 * and [BandAppsCache]). The last known selection is remembered on the phone.
 */
class ReplyKeyboardSection(private val act: Activity, private val ui: Ui) : BandUiJobs.Listener {
    companion object { const val OWNER = "Reply keyboard" }
    private val prefs = act.getSharedPreferences("replykbd", android.content.Context.MODE_PRIVATE)
    private lateinit var content: LinearLayout
    private lateinit var section: Ui.Collapsible

    private fun remembered(): ReplyKeyboard.Current? {
        val state = prefs.getString("state", null)?.let { s -> runCatching { ReplyKeyboard.State.valueOf(s) }.getOrNull() } ?: return null
        return ReplyKeyboard.Current(state, prefs.getInt("slot", -1).takeIf { it >= 0 }, prefs.getString("name", null))
    }

    private fun remember(c: ReplyKeyboard.Current) {
        prefs.edit().putString("state", c.state.name).putInt("slot", c.slot ?: -1).putString("name", c.name).putLong("at", System.currentTimeMillis()).apply()
    }

    private fun currentText(c: ReplyKeyboard.Current?): String = when (c?.state) {
        null -> act.getString(R.string.replykbd_unknown)
        ReplyKeyboard.State.NONE -> act.getString(R.string.replykbd_current_none)
        ReplyKeyboard.State.OK -> act.getString(R.string.replykbd_current, c.name ?: "?", c.slot ?: -1)
        ReplyKeyboard.State.CHANGED -> act.getString(R.string.replykbd_current_changed, c.slot ?: -1)
    }

    private fun table(): List<BandInstall.Slot?>? = BandUiJobs.appTable ?: BandAppsCache.load(act)?.table

    /** The collapsed section card; its content follows every band job ([start] / [stop]). */
    fun build(): View {
        content = ui.column()
        section = ui.sectionCollapsible(act.getString(R.string.replykbd_title), content)
        render()
        return ui.sectionCard(section)
    }

    fun start() { BandUiJobs.observe(this); render() }
    fun stop() = BandUiJobs.remove(this)
    override fun bandJobChanged() { if (!act.isDestroyed && !act.isFinishing) render() }

    private fun render() {
        if (!::content.isInitialized) return
        content.removeAllViews()
        content.addView(ui.muted(act.getString(R.string.replykbd_body)))
        val current = remembered()
        content.addView(ui.text(currentText(current), 14f).apply { setPadding(0, ui.dp(8), 0, 0) })
        val busy = BandUiJobs.running
        val catalog = BandAppUpdates.load(act)
        val table = table()
        val choices = ReplyKeyboard.choices(catalog.index, table)
        when {
            table == null -> content.addView(ui.muted(act.getString(R.string.replykbd_read_first)).apply { setPadding(0, ui.dp(8), 0, 0) })
            choices.isEmpty() -> content.addView(ui.muted(act.getString(R.string.replykbd_none_installed)).apply { setPadding(0, ui.dp(8), 0, 0) })
            else -> content.addView(ui.muted(act.getString(R.string.replykbd_list_hint)).apply { setPadding(0, ui.dp(8), 0, 0) })
        }
        choices.forEach { c ->
            val selected = current?.state == ReplyKeyboard.State.OK && current.slot == c.slot
            content.addView(choiceRow(c, table?.getOrNull(c.slot)?.sha256, catalog, selected, busy))
        }
        content.addView(BandPicker.row(ui, act.getString(if (current?.state == ReplyKeyboard.State.NONE) R.string.replykbd_choice_none_selected else R.string.replykbd_choice_none), null, false) {
            if (!BandUiJobs.running) confirm(null)
        }.apply { alpha = if (busy) .5f else 1f })
        val status = ui.status()
        val check = ui.secondary(act.getString(R.string.replykbd_check)) { run(null, Job.CHECK) }
        val read = ui.secondary(act.getString(R.string.replykbd_read)) { run(null, Job.READ_APPS) }
        ui.enable(check, !busy); ui.enable(read, !busy)
        content.addView(ui.row(read, check, gravity = Gravity.START).apply { setPadding(0, ui.dp(10), 0, 0) })
        content.addView(status)
        if (BandUiJobs.owner == OWNER && BandUiJobs.message.isNotEmpty()) {
            ui.bandResult(null, status, BandUiJobs.message, when { BandUiJobs.running -> Ui.Outcome.PENDING; BandUiJobs.error -> Ui.Outcome.FAIL; else -> Ui.Outcome.OK })
            if (BandUiJobs.running) section.expand()
        }
    }

    /** One installed app: its icon, name (✓ when selected) and "v1.0 · slot 13". */
    private fun choiceRow(c: ReplyKeyboard.Choice, sha256: String?, catalog: BandAppUpdates.Snapshot, selected: Boolean, busy: Boolean): View {
        val row = LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
            background = ui.rounded(0xFF303030.toInt(), 16); setPadding(ui.dp(10), ui.dp(10), ui.dp(10), ui.dp(10))
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(8) }
            isClickable = true; setOnClickListener { if (!BandUiJobs.running) confirm(c) }
            alpha = if (busy) .5f else 1f
        }
        row.addView(icon(c, sha256, catalog), LinearLayout.LayoutParams(ui.dp(44), ui.dp(44)).apply { marginEnd = ui.dp(12) })
        val version = c.version?.let { act.getString(R.string.replykbd_version, it) } ?: act.getString(R.string.bandapps_other_build)
        val text = ui.column().apply {
            addView(ui.text(if (selected) "${c.name} ✓" else c.name, 15f, bold = selected))
            addView(ui.muted(act.getString(R.string.replykbd_choice_detail, version, c.slot)))
        }
        row.addView(text, LinearLayout.LayoutParams(0, -2, 1f))
        return row
    }

    /** The installed build's own icon (catalog entry with the slot's bytes), else the packaged or catalog icon of that name, else its first letter. */
    private fun icon(c: ReplyKeyboard.Choice, sha256: String?, catalog: BandAppUpdates.Snapshot): View {
        val view = ImageView(act).apply { scaleType = ImageView.ScaleType.FIT_CENTER }
        val exact = sha256?.let { sha -> catalog.index.entries.firstOrNull { it.discoveredSlot == null && it.sha256 == sha } }
        val shown = if (exact != null) (exact.customLabel == null && BandVisuals.appIcon(view, exact.name)) || BandIcons.bitmap(act, exact, catalog)?.also { view.setImageBitmap(it) } != null
            else BandVisuals.appIcon(view, c.name)
        if (shown) return view
        return ui.text(c.name.take(1).uppercase(), 20f, bold = true).apply {
            gravity = Gravity.CENTER; background = ui.rounded(0xFF505050.toInt(), 12)
        }
    }

    private fun confirm(choice: ReplyKeyboard.Choice?) {
        val message = if (choice == null) act.getString(R.string.replykbd_confirm_none) else act.getString(R.string.replykbd_confirm, choice.name, choice.slot)
        AppDialog.Builder(act).setTitle(act.getString(R.string.replykbd_title)).setMessage(message)
            .setPositiveButton(act.getString(R.string.replykbd_save)) { _, _ -> run(choice, Job.SELECT) }.setNegativeButton(R.string.cancel, null).show()
    }

    private fun busyElsewhere() = SyncRunner.isRunning() || MapJob.phase == MapJob.Phase.SENDING || PosProbeJob.running || BandLink.busyForRequests

    private enum class Job { SELECT, CHECK, READ_APPS }

    /** SELECT: write [choice] (null = None); CHECK: read kbd.cfg and the selected slot's header; READ_APPS: read every Hub slot (the list's source). */
    private fun run(choice: ReplyKeyboard.Choice?, job: Job) {
        if (BandUiJobs.running) return
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); return
        }
        if (busyElsewhere()) { ui.failureDialog(act.getString(R.string.replykbd_title), BandLink.busyText(act.getString(R.string.map_send_busy))); return }
        val write = job == Job.SELECT
        val busyText = act.getString(when (job) { Job.SELECT -> R.string.replykbd_saving; Job.CHECK -> R.string.replykbd_reading; Job.READ_APPS -> R.string.replykbd_reading_apps })
        if (!BandUiJobs.begin(OWNER, busyText)) return
        val ctx = act.applicationContext
        try {
            Execution.worker.execute {
                val outcome = runCatching {
                    BandLink.use(ctx, timeoutMs = 150_000, who = OWNER) { files ->
                        when (job) {
                            Job.SELECT -> ReplyKeyboard.select(files, choice)
                            Job.CHECK -> ReplyKeyboard.read(files)
                            Job.READ_APPS -> BandInstall.list(files)
                        }
                    }
                }
                act.runOnUiThread {
                    outcome.onSuccess { r ->
                        when (r) {
                            is ReplyKeyboard.Current -> { remember(r); BandUiJobs.finish(currentText(r), false, write) }
                            is List<*> -> {
                                @Suppress("UNCHECKED_CAST") val t = r as List<BandInstall.Slot?>
                                // A full read of every slot is the truth for the Band apps screen too.
                                BandUiJobs.appTable = t
                                runCatching { BandAppsCache.save(ctx, t, System.currentTimeMillis()) }
                                DesyncStore.clear(ctx, BandSection.APPS)
                                BandUiJobs.finish(act.getString(R.string.replykbd_apps_read, t.count { it?.name != null }), false, false)
                            }
                        }
                    }.onFailure {
                        // A write that stopped after it started leaves kbd.cfg in an unknown state; the glue then shows "No keyboard selected" (a damaged file fails its CRC).
                        if (write && it is BandInstall.WriteFailed) prefs.edit().remove("state").apply()
                        BandUiJobs.finish(it.message ?: it.javaClass.simpleName, true, write)
                        val title = when (job) { Job.SELECT -> R.string.replykbd_save_failed; Job.CHECK -> R.string.replykbd_read_failed; Job.READ_APPS -> R.string.replykbd_apps_failed }
                        ui.failureDialog(act.getString(title), "reply keyboard", it, write, retry = { run(choice, job) })
                    }
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) { BandUiJobs.finish(act.getString(R.string.busy), true) }
    }
}
