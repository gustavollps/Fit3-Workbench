package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView

/**
 * Storage tab card "Storage manager": a folder view of the folders our band apps write (Advanced: all of the band's /user and /nand) with per-file Save-to-phone, Move/rename and Delete, the data migration of band apps ([BandMigration]), an upload button and a new-folder button (both inside [BandStorageManager.UPLOAD_DIR] and below), one directory per request ([BandStorageManager], docs/storage-manager.md).
 * It needs the Storage manager band app open on the band. Each action is one band session; folder sizes are the firmware's one-level figures, and a whole-folder sum is a separate request.
 */
class StorageManagerCard(private val act: Activity, private val ui: Ui) : BandUiJobs.Listener {
    private lateinit var status: TextView
    private lateinit var content: LinearLayout
    private lateinit var bars: LinearLayout
    private lateinit var hint: TextView
    /** The Advanced view's /user and /nand buttons ([BandStorageManager.ROOTS]). The simple view has none: its folders are rows ([BandStorageManager.simpleTop]). */
    private val rootButtons = mutableListOf<Button>()
    private lateinit var advancedBox: android.widget.CheckBox
    private val prefs get() = act.getSharedPreferences("storage_manager", android.content.Context.MODE_PRIVATE)
    /** Advanced: the whole of /user and /nand (every firmware file). Off (the default): only the folders our band apps write. */
    private var advanced: Boolean
        get() = prefs.getBoolean("advanced", false)
        set(v) { prefs.edit().putBoolean("advanced", v).apply() }
    private lateinit var migrateBox: LinearLayout
    private var seenRevision = BandUiJobs.revision
    private var path: String? = null
    private val seq = BandStorageManager.Seq()

    fun build(): View {
        BandUiJobs.observe(this)
        status = ui.status(); content = ui.column(); bars = ui.column(); hint = ui.muted("").apply { setPadding(0, ui.dp(6), 0, 0) }
        rootButtons.clear()
        for (p in BandStorageManager.ROOTS) rootButtons += ui.secondary(p) { open(p) }
        advancedBox = android.widget.CheckBox(act).apply {
            text = act.getString(R.string.stm_advanced); textSize = 14f; setTextColor(ui.color(R.color.text)); isChecked = advanced
            setOnCheckedChangeListener { _, on -> advanced = on; path?.let { if (!BandStorageManager.visible(it, on)) path = null }; render(); updateState() }
        }
        migrateBox = ui.column()
        val card = ui.card(bars, hint, migrateBox, ui.row(advancedBox, *rootButtons.toTypedArray(), gravity = Gravity.START), status, content)
        if (path?.let { BandStorageManager.visible(it, advanced) } == false) path = null
        render(); updateState()
        return card
    }

    override fun bandJobChanged() {
        if (!::status.isInitialized || act.isDestroyed || act.isFinishing) return
        updateState()
        if (BandUiJobs.owner != OWNER) return
        val anchor = rootButtons.getOrNull(BandStorageManager.ROOTS.indexOf(jobRoot)).takeIf { advanced }
        if (BandUiJobs.running) { ui.bandResult(anchor, status, BandUiJobs.message, Ui.Outcome.PENDING); return }
        val fresh = seenRevision != BandUiJobs.revision; seenRevision = BandUiJobs.revision
        ui.bandResult(anchor, status, BandUiJobs.message, if (BandUiJobs.error) Ui.Outcome.FAIL else Ui.Outcome.OK, fresh)
        render()
    }

    /** Caches a fresh listing; one of /user also settles every armed data migration ([BandMigration.settleAll]). */
    private fun keep(l: BandStorageManager.Listing) {
        cache.putListing(l, System.currentTimeMillis())
        if (l.path == "/user") BandMigration.settleAll(act.applicationContext, l.entries.filter { !it.dir && !it.cut }.map { it.name }, !l.capped)
    }

    private fun table() = BandUiJobs.appTable ?: BandAppsCache.load(act)?.table
    /** True/false when the cached band app table says the Storage manager is (not) on the band; null when no table was read yet. */
    private fun installed(): Boolean? = table()?.any { it?.name == APP }
    /** True when the band holds a Storage manager build this companion knows to be older than [BandStorageManager.MIN_VERSION]. */
    private fun outdated(): Boolean = table()?.firstOrNull { it?.name == APP }?.let { !BandStorageManager.capable(BandAppUpdates.load(act).index.versionOf(APP, it)) } == true
    /** The hint when the card cannot be used (missing or outdated Storage manager), else null. */
    private fun blocker(): String? = when { installed() == false -> act.getString(R.string.stm_install_hint); outdated() -> act.getString(R.string.stm_update_hint); else -> null }

    /** Greys the whole section while the app is known to be missing, and says what to do. */
    private fun updateState() {
        val block = blocker(); val usable = block == null
        val adv = advanced
        for (b in rootButtons) { b.visibility = if (adv) View.VISIBLE else View.GONE; ui.enable(b, usable && !BandUiJobs.running) }
        ui.enable(advancedBox, !BandUiJobs.running)
        bars.alpha = if (usable) 1f else .4f; content.alpha = if (usable) 1f else .4f
        hint.text = block ?: ""
        renderBars(); renderMigrations()
    }

    /** The two storage devices as usage bars: the figures the Storage manager saved (a folder read refreshes them too), red above 90 %. */
    private fun renderBars() {
        bars.removeAllViews()
        val (m, at) = BandStorageStore.latestSpace(act) ?: run { bars.addView(ui.muted(act.getString(R.string.stm_no_figures)).apply { setPadding(0, ui.dp(10), 0, 0) }); return }
        m.user?.let { bars.addView(device(act.getString(R.string.storage_user), act.getString(R.string.storage_user_note), it)) }
        m.nand?.let { bars.addView(device(act.getString(R.string.storage_system), act.getString(R.string.storage_system_note), it)) }
        bars.addView(ui.muted(act.getString(R.string.stm_figures_at, java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM, java.text.DateFormat.SHORT).format(java.util.Date(at)))).apply { textSize = 12f })
    }

    private fun device(title: String, note: String, d: BandSpace.Device): View {
        val tint = ui.color(if (d.full) R.color.danger_strong else R.color.band_ok)
        return ui.column().apply {
            setPadding(0, ui.dp(8), 0, ui.dp(8))
            addView(ui.titleRow(ui.text(title, 15f, bold = true), null, ui.text(BandSpace.percent(d.fraction), 15f, tint, bold = true)))
            addView(UsageBar(act, ui.color(R.color.surface_raised), 12).apply { set(d.fraction, tint) }, LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(6) })
            addView(ui.muted(act.getString(if (d.full) R.string.storage_free_of_full else R.string.storage_free_of, BandSpace.size(d.free), BandSpace.size(d.total))).apply { setPadding(0, ui.dp(5), 0, 0) })
            addView(ui.muted(note).apply { textSize = 12f })
        }
    }

    private fun render() {
        content.removeAllViews()
        if (!advanced && (path ?: BandStorageManager.SIMPLE_TOP) == BandStorageManager.SIMPLE_TOP) { renderSimpleTop(); return }
        val item = path?.let { cache.get(it) } ?: return
        val l = item.listing
        content.addView(ui.text(l.path, 14f, bold = true).apply { setPadding(0, ui.dp(12), 0, ui.dp(2)) })
        content.addView(ui.muted(act.getString(R.string.stm_folder_line, BandSpace.size(l.dirSize), l.entries.size) + if (l.capped) " " + act.getString(R.string.stm_capped) else "").apply { textSize = 12f })
        val t = item.tree
        if (t != null) content.addView(ui.muted(act.getString(if (t.partial) R.string.stm_tree_partial else R.string.stm_tree, BandSpace.size(t.sum), t.visited)).apply { textSize = 12f })
        if (!justRead) content.addView(cachedLine(item))
        content.addView(toolbar(l.path))
        if (l.entries.isEmpty()) content.addView(ui.muted(act.getString(R.string.storage_none)).apply { setPadding(0, ui.dp(8), 0, 0) })
        rows(l.path, l.entries)
    }

    private fun cachedLine(item: BandStorageManager.Cache.Item) = ui.muted(act.getString(R.string.stm_cached, java.text.DateFormat.getTimeInstance(java.text.DateFormat.SHORT).format(java.util.Date(item.readAt)))).apply { textSize = 12f }

    private fun rows(dir: String, entries: List<BandStorageManager.Entry>) {
        val biggest = entries.maxOfOrNull { it.size }?.coerceAtLeast(1) ?: 1
        for (e in BandStorageManager.sorted(entries, sort, desc)) content.addView(row(dir, e, biggest))
    }

    /** The simple view's top: the app folders as normal rows, shown with no band session (sizes once /user was read; Refresh reads it). /user's own total and entry count are left out: they include what is hidden here. */
    private fun renderSimpleTop() {
        val top = BandStorageManager.SIMPLE_TOP; val item = cache.get(top)
        content.addView(ui.text(top, 14f, bold = true).apply { setPadding(0, ui.dp(12), 0, ui.dp(2)) })
        if (item != null && !justRead) content.addView(cachedLine(item))
        content.addView(toolbar(top))
        rows(top, BandStorageManager.simpleTop(item?.listing))
    }

    private fun row(dir: String, e: BandStorageManager.Entry, biggest: Long): View {
        val name = e.name + if (e.cut) "…" else ""
        val line = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        if (e.dir) line.addView(android.widget.ImageView(act).apply { setImageResource(R.drawable.ic_folder); setColorFilter(ui.color(R.color.text_secondary)); setPadding(0, 0, ui.dp(8), 0) })
        line.addView(ui.text(name, 14f), LinearLayout.LayoutParams(0, -2, 1f))
        line.addView(ui.text(when { e.failed -> "?"; e.size == BandStorageManager.SIZE_UNKNOWN -> ""; else -> BandSpace.size(e.size) }, 14f))
        val full = BandStorageManager.child(dir, e.name)
        fun rowIcon(icon: Int, label: String, onClick: () -> Unit) = line.addView(android.widget.ImageView(act).apply {
            setImageResource(icon); setColorFilter(ui.color(R.color.text_secondary)); scaleType = android.widget.ImageView.ScaleType.CENTER
            contentDescription = label; isClickable = true; isFocusable = true
            layoutParams = LinearLayout.LayoutParams(ui.dp(40), ui.dp(40)).apply { marginStart = ui.dp(4) }
            setOnClickListener { onClick() }
        })
        if (!e.dir && !e.cut && !e.failed && BandStorageManager.downloadable(full, e.size)) rowIcon(R.drawable.ic_download, act.getString(R.string.stm_download)) { confirmDownload(dir, e, full) }
        if (!e.dir && !e.cut && BandStorageManager.deletable(full)) rowIcon(R.drawable.ic_rename, act.getString(R.string.stm_move)) { askMove(dir, e, full) }
        if (!e.dir && !e.cut && BandStorageManager.deletable(full)) rowIcon(R.drawable.ic_delete, act.getString(R.string.stm_delete)) { confirmDelete(dir, e, full) }
        return ui.column().apply {
            setPadding(0, ui.dp(8), 0, ui.dp(4)); addView(line)
            addView(UsageBar(act, ui.color(R.color.surface_raised), 4).apply { set(e.size.coerceAtLeast(0).toDouble() / biggest, ui.color(R.color.text_secondary)) }, LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(6) })
            if (e.dir && !e.cut) { isClickable = true; setOnClickListener { open(BandStorageManager.child(dir, e.name)) } }
        }
    }

    /** Opens [p] (read from the band: the Storage manager band app must be open). */
    fun openFolder(p: String) = open(p, refresh = true)

    /** A folder already read (and the simple view's top, always) is shown at once, with no band session; Refresh reads the band again. */
    private fun open(p: String, refresh: Boolean = false) {
        if (!refresh && (cache.get(p) != null || !advanced && p == BandStorageManager.SIMPLE_TOP)) { path = p; justRead = false; render(); return }
        job(p, R.string.stm_reading) { files, _ ->
            keep(BandStorageManager.list(files::read, files::write, { Thread.sleep(it) }, p, seq::next)); path = p; justRead = true
            // The app rewrites /user/space.txt when it opens: take the figures while the session is open (best effort, the folder view does not depend on it).
            runCatching { BandSpace.parse(files.read(BandSpace.PATH, BandSpace.MAX)) }.getOrNull()?.let { m -> BandStorageStore.saveSpace(act, m, System.currentTimeMillis()) }
        }
    }

    /** One file-manager row: Up and Refresh on the left, the sort order on the right. Tapping the sort icon steps size (largest first), size (smallest first), name (A-Z), name (Z-A). */
    private fun toolbar(current: String): View {
        val up = BandStorageManager.parent(current, advanced)
        val bUp = iconButton(R.drawable.ic_up_arrow, act.getString(R.string.stm_up)) { up?.let { open(it) } }.also { ui.enable(it, up != null) }
        val bRefresh = iconButton(R.drawable.ic_refresh, act.getString(R.string.stm_refresh)) { open(current, refresh = true) }
        val bUpload = iconButton(R.drawable.ic_upload, act.getString(R.string.stm_upload)) { pickUpload(current) }
        val bFolder = iconButton(R.drawable.ic_folder_add, act.getString(R.string.stm_new_folder)) { askFolder(current) }
        val key = sort == BandStorageManager.Sort.SIZE
        val bSort = iconButton(
            if (key) (if (desc) R.drawable.ic_sort_size_desc else R.drawable.ic_sort_size_asc) else (if (desc) R.drawable.ic_sort_name_desc else R.drawable.ic_sort_name_asc),
            act.getString(when { key && desc -> R.string.stm_sort_size_desc; key -> R.string.stm_sort_size_asc; desc -> R.string.stm_sort_name_desc; else -> R.string.stm_sort_name_asc })) {
            when { sort == BandStorageManager.Sort.SIZE && desc -> desc = false
                sort == BandStorageManager.Sort.SIZE -> { sort = BandStorageManager.Sort.NAME; desc = false }
                !desc -> desc = true
                else -> { sort = BandStorageManager.Sort.SIZE; desc = true } }
            render()
        }
        return LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; setPadding(0, ui.dp(10), 0, ui.dp(4))
            addView(bUp); addView(bRefresh, LinearLayout.LayoutParams(-2, -2).apply { marginStart = ui.dp(10) })
            addView(bUpload, LinearLayout.LayoutParams(-2, -2).apply { marginStart = ui.dp(10) })
            addView(bFolder, LinearLayout.LayoutParams(-2, -2).apply { marginStart = ui.dp(10) })
            addView(View(act), LinearLayout.LayoutParams(0, 1, 1f))
            addView(bSort)
        }
    }

    private fun iconButton(icon: Int, label: String, onClick: () -> Unit) = android.widget.ImageView(act).apply {
        setImageResource(icon); scaleType = android.widget.ImageView.ScaleType.CENTER; setColorFilter(ui.color(R.color.text))
        setBackgroundResource(R.drawable.bg_button_secondary); contentDescription = label; isClickable = true; isFocusable = true
        layoutParams = LinearLayout.LayoutParams(ui.dp(44), ui.dp(44)); setOnClickListener { onClick() }
    }

    /** Set by a job's work to replace the generic "Done." with what happened. */
    @Volatile private var doneText: String? = null

    /** [transfer]: a file moves (up to minutes), so the session is bounded by silence, not by the 90 s of a short request. */
    private fun job(at: String, running: Int, transfer: Boolean = false, runningText: String? = null, after: () -> Unit = {}, failed: () -> Unit = {}, notOpen: String? = null, work: (BandFiles, Unit) -> Unit): Boolean {
        doneText = null
        if (BandUiJobs.running || blocker() != null) return false
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); ui.setStatus(status, act.getString(R.string.tiles_allow_nearby)); return false
        }
        if (SyncRunner.isRunning() || MapJob.phase == MapJob.Phase.SENDING || PosProbeJob.running || BandLink.busyForRequests) { ui.setStatus(status, BandLink.busyText(act.getString(R.string.map_send_busy)), true); return false }
        jobRoot = BandStorageManager.rootOf(at)   // before begin: it already redraws
        if (!BandUiJobs.begin(OWNER, runningText ?: act.getString(running))) return false
        try {
            Execution.worker.execute {
                val outcome = runCatching { BandLink.use(act.applicationContext, timeoutMs = if (transfer) 20 * 60_000L else 90_000, idleMs = if (transfer) 90_000L else 0L, who = OWNER) { files -> work(files, Unit) } }
                act.runOnUiThread {
                    outcome.onSuccess { BandUiJobs.finish(doneText ?: act.getString(R.string.stm_done)); after() }.onFailure { BandUiJobs.finish(if (it is BandStorageManager.NotOpen && notOpen != null) notOpen else errorText(it), true); failed() }
                    updateState()
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) { BandUiJobs.finish(act.getString(R.string.busy), true) }
        return true
    }

    /** A transfer's progress, called on the link's worker thread: [BandUiJobs] listeners redraw views, so it is posted to the main thread (from the worker it threw CalledFromWrongThreadException and aborted the download). */
    private fun progress(done: Int, total: Int, text: String) {
        val percent = if (total > 0) (done * 100L / total).toInt() else 0
        act.runOnUiThread { BandUiJobs.reportProgress(percent, text) }
    }

    private fun errorText(e: Throwable): String = when {
        e is BandStorageManager.NotOpen || e is BandStorageManager.Blocked || e is BandStorageManager.Refused -> e.message ?: ""
        e is LinkException && e.kind == SyncError.BAND_BUSY -> e.message ?: act.getString(R.string.busy)
        e is LinkException && e.kind == SyncError.BAND_ERROR -> act.getString(R.string.err_BAND_ERROR, e.message)
        e is LinkException -> act.getString(act.resources.getIdentifier("err_${e.kind.name}", "string", act.packageName).takeIf { it != 0 } ?: R.string.busy)
        else -> act.getString(R.string.err_BAND_ERROR, e.message ?: e.javaClass.simpleName)
    }

    private fun confirmDelete(dir: String, e: BandStorageManager.Entry, full: String) {
        if (BandUiJobs.running) return
        AppDialog.Builder(act).setTitle(R.string.stm_delete_title).setMessage(act.getString(R.string.stm_delete_msg, e.name, BandSpace.size(e.size), dir))
            .setPositiveButton(R.string.stm_delete) { _, _ -> deleteFile(dir, full, e.name) }.setNegativeButton(android.R.string.cancel, null).show()
    }

    /** One DELETE request (the band checks the file is gone with a second stat), then the folder is read again so the row and the sums are true. */
    private fun deleteFile(dir: String, full: String, name: String) {
        job(dir, R.string.stm_deleting) { files, _ ->
            BandStorageManager.delete(files::read, files::write, { Thread.sleep(it) }, full, seq.next())
            keep(BandStorageManager.list(files::read, files::write, { Thread.sleep(it) }, dir, seq::next)); path = dir; justRead = true
            doneText = act.getString(R.string.stm_deleted, name)
        }
    }

    /** Asks for the new path (the same folder by default) and sends one MOVE request; the band refuses an existing target and checks the result itself. */
    private fun askMove(dir: String, e: BandStorageManager.Entry, full: String) {
        if (BandUiJobs.running) return
        val input = android.widget.EditText(act).apply { setText(full); setSingleLine(); filters = arrayOf(android.text.InputFilter.LengthFilter(BandStorageManager.PATH_MAX)); setSelection(full.lastIndexOf('/') + 1, full.length) }
        AppDialog.Builder(act).setTitle(R.string.stm_move_title).setMessage(act.getString(R.string.stm_move_msg, e.name)).setView(input)
            .setPositiveButton(R.string.stm_move_go) { _, _ -> moveFile(dir, full, input.text.toString().trim()) }.setNegativeButton(android.R.string.cancel, null).show()
    }

    private fun moveFile(dir: String, full: String, to: String) {
        if (to == full) return
        if (!BandStorageManager.movable(full, to)) { ui.setStatus(status, act.getString(R.string.stm_move_refused, full, to), true); return }
        val toDir = to.substringBeforeLast('/')
        if (cache.get(toDir)?.listing?.entries?.any { it.name == to.substringAfterLast('/') } == true) { ui.setStatus(status, act.getString(R.string.stm_move_exists, to), true); return }
        job(dir, R.string.stm_moving) { files, _ ->
            val pause = { ms: Long -> Thread.sleep(ms) }
            BandStorageManager.move(files::read, files::write, pause, full, to, seq.next())
            cache.clear()   // two folders changed (and their sums)
            keep(BandStorageManager.list(files::read, files::write, pause, dir, seq::next)); path = dir; justRead = true
            doneText = act.getString(R.string.stm_moved, full.substringAfterLast('/'), to)
        }
    }

    // ---- Data migration ([BandMigration]) ----

    /** One line and a Migrate button for each app whose migration is not settled. */
    private fun renderMigrations() {
        if (!::migrateBox.isInitialized) return
        migrateBox.removeAllViews()
        val open = BandMigration.SPECS.filter { BandMigration.showsNotice(BandMigration.state(act, it)) }
        if (open.isEmpty()) return
        migrateBox.addView(ui.text(act.getString(R.string.migrate_section), 14f, bold = true).apply { setPadding(0, ui.dp(12), 0, ui.dp(4)) })
        for (s in open) {
            val line = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
            line.addView(BandMigration.dot(act, ui).apply { (layoutParams as LinearLayout.LayoutParams).marginEnd = ui.dp(8) })
            line.addView(ui.text(act.getString(R.string.migrate_line, s.app), 13f), LinearLayout.LayoutParams(0, -2, 1f))
            migrateBox.addView(line)
            migrateBox.addView(ui.row(
                ui.secondary(act.getString(R.string.migrate_action)) { migrate(s.app) }.also { ui.enable(it, !BandUiJobs.running) },
                ui.secondary(act.getString(R.string.migrate_delete)) { migrate(s.app, BandMigration.Action.DELETE) }.also { ui.enable(it, !BandUiJobs.running) },
                gravity = Gravity.START))
        }
    }

    /** Every entry of [p], or null when the band cannot open it (a missing folder). */
    private fun listOrNull(files: BandFiles, p: String): BandStorageManager.Listing? = try {
        BandStorageManager.list(files::read, files::write, { Thread.sleep(it) }, p, seq::next)
    } catch (e: BandStorageManager.Refused) { if (e.status == 3) null else throw e }

    private class Found(val plan: BandMigration.Plan)
    @Volatile private var found: Found? = null

    /**
     * [BandMigration.Action.MIGRATE]: reads /user and the app's folder in one session, records what it found ([BandMigration.afterListing]), then asks
     * before changing anything. [BandMigration.Action.DELETE]: first says to open the Storage manager on the band, then the same check, then asks before
     * deleting the old files. With no old data, a missing app folder is created in the same session ([BandMigration.Plan.createDir]).
     */
    fun migrate(app: String, action: BandMigration.Action = BandMigration.Action.MIGRATE) {
        val spec = BandMigration.spec(app) ?: return
        blocker()?.let { ui.setStatus(status, it, true); return }
        if (action == BandMigration.Action.DELETE) {
            AppDialog.Builder(act).setTitle(act.getString(R.string.migrate_delete_title, app)).setMessage(act.getString(R.string.migrate_delete_intro, app))
                .setPositiveButton(R.string.migrate_delete_continue) { _, _ -> check(spec) { f -> if (!f.plan.empty) confirmDelete(spec, f) } }
                .setNegativeButton(android.R.string.cancel, null).show()
            return
        }
        check(spec) { decide(spec, it) }
    }

    private fun check(spec: BandMigration.Spec, then: (Found) -> Unit) {
        val app = spec.app
        found = null
        job("/user", 0, runningText = act.getString(R.string.migrate_checking, app), after = { found?.let(then) }, notOpen = act.getString(R.string.migrate_not_open)) { files, _ ->
            val pause = { ms: Long -> Thread.sleep(ms) }
            val user = BandStorageManager.list(files::read, files::write, pause, "/user", seq::next)
            if (BandMigration.state(act, spec) == null) BandMigration.save(act, spec, BandMigration.State.UNKNOWN)
            keep(user)      // records what it found for every armed app
            val plan = BandMigration.plan(spec, user.entries, listOrNull(files, spec.dir)?.entries)
            found = Found(plan)
            doneText = when {
                !plan.empty -> act.getString(R.string.stm_done)
                plan.createDir -> {
                    for (st in BandMigration.steps(spec, plan, null)) if (st is BandMigration.Step.MakeDir) BandStorageManager.makeAppFolder(files::read, files::write, pause, st.path, seq.next())
                    cache.clear()
                    act.getString(R.string.migrate_none_folder, app, spec.dir)
                }
                else -> act.getString(R.string.migrate_none, app)
            }
        }
    }

    /** The last question before "Delete old data": which files go, that they cannot be recovered, and that the app's current data stays. */
    private fun confirmDelete(spec: BandMigration.Spec, f: Found) {
        val items = f.plan.items
        val names = items.take(12).joinToString(", ") { it.from.substringAfterLast('/') } + if (items.size > 12) ", …" else ""
        AppDialog.Builder(act).setTitle(act.getString(R.string.migrate_delete_confirm_title, items.size, spec.app))
            .setMessage(act.getString(R.string.migrate_delete_confirm_msg, names, spec.app, spec.dir))
            .setPositiveButton(R.string.migrate_keep_go) { _, _ ->
                execute(spec, BandMigration.deleteSteps(spec, f.plan), { p -> BandMigration.lostLib(f.plan, p)?.let { BandLibs.store(act).remove(it) } }) { _, removed -> act.getString(R.string.migrate_deleted, spec.app, removed) }
            }.setNegativeButton(android.R.string.cancel, null).show()
    }

    private fun decide(spec: BandMigration.Spec, f: Found) {
        val plan = f.plan
        if (plan.empty) return
        if (plan.conflicts.isEmpty()) {
            AppDialog.Builder(act).setTitle(act.getString(R.string.migrate_confirm_title, spec.app))
                .setMessage(act.getString(R.string.migrate_confirm_msg, plan.items.count { it.to != null }, spec.dir, plan.items.count { it.to == null }))
                .setPositiveButton(R.string.migrate_action) { _, _ -> run(spec, plan, null) }.setNegativeButton(android.R.string.cancel, null).show()
            return
        }
        val titles = MusicBandCache.load(act)?.slots.orEmpty().mapNotNull { sl -> sl.track?.let { sl.slot to it.title } }.toMap()
        val names = plan.conflicts.take(12).joinToString(", ") { BandMigration.conflictLabel(it, titles) } + if (plan.conflicts.size > 12) ", …" else ""
        AppDialog.Builder(act).setTitle(act.getString(R.string.migrate_conflict_title, spec.app))
            .setMessage(act.getString(R.string.migrate_conflict_msg, plan.conflicts.size, names, spec.app))
            .setPositiveButton(R.string.migrate_replace) { _, _ -> run(spec, plan, BandMigration.Choice.REPLACE) }
            .setNeutralButton(R.string.migrate_keep) { _, _ -> confirmKeep(spec, f, names) }
            .setNegativeButton(android.R.string.cancel, null).show()   // Cancel: nothing changes, the state stays PENDING
    }

    /** "Keep new" deletes the old conflicting files from the band: said plainly and confirmed first; Back returns to the conflict choice. */
    private fun confirmKeep(spec: BandMigration.Spec, f: Found, names: String) {
        val plan = f.plan
        AppDialog.Builder(act).setTitle(R.string.migrate_keep_title)
            .setMessage(act.getString(R.string.migrate_keep_msg, plan.conflicts.size, names))
            .setPositiveButton(R.string.migrate_keep_go) { _, _ -> run(spec, plan, BandMigration.Choice.KEEP_NEW) }
            .setNegativeButton(R.string.migrate_keep_back) { _, _ -> decide(spec, f) }.show()
    }

    /**
     * Runs the steps, then reads /user again: DONE only when every step was verified by the band and no old file is left (also after "Keep new",
     * which deleted the old conflicting files); otherwise PENDING. The cached folder views and the Music listing are dropped either way.
     */
    private fun run(spec: BandMigration.Spec, plan: BandMigration.Plan, choice: BandMigration.Choice?) {
        val replaced = plan.replaced.size + if (choice == BandMigration.Choice.REPLACE) plan.conflicts.size else 0
        val done = if (spec === BandMigration.MUSIC) R.string.migrate_done_restart else R.string.migrate_done
        execute(spec, BandMigration.steps(spec, plan, choice)) { moved, removed -> act.getString(done, spec.app, moved, removed - replaced, replaced) }
    }

    /** Runs [steps] in one session and judges the result from a fresh /user listing ([BandMigration.afterRun]); [doneText] gets the moved and removed counts, [deleted] each path once it is gone. */
    private fun execute(spec: BandMigration.Spec, steps: List<BandMigration.Step>, deleted: (String) -> Unit = {}, doneText: (Int, Int) -> String) {
        val ctx = act.applicationContext
        fun invalidate() {
            cache.clear()
            MusicBandCache.load(ctx)?.let { if (spec === BandMigration.MUSIC) MusicBandCache.save(ctx, it.copy(stale = true)) }
        }
        job("/user", 0, transfer = true, runningText = act.getString(R.string.migrate_running, spec.app, 0, steps.size), notOpen = act.getString(R.string.migrate_not_open), failed = {
            BandMigration.save(ctx, spec, BandMigration.afterRun(failed = true, remaining = true, complete = false)); invalidate()
        }) { files, _ ->
            val pause = { ms: Long -> Thread.sleep(ms) }
            var moved = 0; var removed = 0
            try {
                steps.forEachIndexed { i, step ->
                    progress(i, steps.size, act.getString(R.string.migrate_running, spec.app, i + 1, steps.size))
                    when (step) {
                        is BandMigration.Step.Move -> { BandStorageManager.move(files::read, files::write, pause, step.from, step.to, seq.next()); moved++ }
                        is BandMigration.Step.Delete -> { BandStorageManager.delete(files::read, files::write, pause, step.path, seq.next()); removed++; deleted(step.path) }
                        is BandMigration.Step.MakeDir -> BandStorageManager.makeAppFolder(files::read, files::write, pause, step.path, seq.next())
                    }
                }
            } finally { invalidate() }
            val user = BandStorageManager.list(files::read, files::write, pause, "/user", seq::next)
            keep(user); path = "/user"; justRead = true
            val left = spec.items(user.entries.filter { !it.dir && !it.cut }.map { it.name })
            BandMigration.save(ctx, spec, BandMigration.afterRun(failed = false, remaining = left.isNotEmpty(), complete = !user.capped))
            this.doneText = if (left.isEmpty()) doneText(moved, removed) else act.getString(R.string.migrate_left, spec.app, left.size)
        }
    }

    private class Picked(val name: String, val data: ByteArray, val tooBig: Boolean, val dir: String)
    private var picked: Picked? = null
    private var uploadDir = BandStorageManager.UPLOAD_DIR

    /** A send from [current] goes into that folder when it is inside the upload tree, otherwise into /user/uploads (the confirmation names it). */
    private fun pickUpload(current: String) {
        if (BandUiJobs.running || blocker() != null) return
        uploadDir = BandStorageManager.uploadTarget(current)
        val i = android.content.Intent(android.content.Intent.ACTION_OPEN_DOCUMENT).apply { addCategory(android.content.Intent.CATEGORY_OPENABLE); type = "*/*" }
        try { act.startActivityForResult(i, PICK) } catch (_: android.content.ActivityNotFoundException) { ui.setStatus(status, act.getString(R.string.stm_upload_picker), true) }
    }

    /** The picker result: reads at most UPLOAD_MAX + 1 bytes off the main thread, then asks for confirmation. */
    fun onUploadPicked(uri: android.net.Uri) {
        Execution.worker.execute {
            val r = runCatching {
                val display = act.contentResolver.query(uri, arrayOf(android.provider.OpenableColumns.DISPLAY_NAME), null, null, null)?.use { if (it.moveToFirst()) it.getString(0) else null } ?: "file"
                val buf = java.io.ByteArrayOutputStream()
                act.contentResolver.openInputStream(uri)!!.use { inp ->
                    val chunk = ByteArray(8192); var total = 0
                    while (total <= BandStorageManager.UPLOAD_MAX) { val n = inp.read(chunk, 0, minOf(chunk.size, BandStorageManager.UPLOAD_MAX + 1 - total)); if (n < 0) break; buf.write(chunk, 0, n); total += n }
                }
                val data = buf.toByteArray()
                Picked(BandStorageManager.uploadName(display), data, data.size > BandStorageManager.UPLOAD_MAX, uploadDir)
            }
            act.runOnUiThread {
                r.onFailure { ui.setStatus(status, act.getString(R.string.stm_upload_unreadable, it.message ?: it.javaClass.simpleName), true) }
                r.onSuccess { confirmUpload(it) }
            }
        }
    }

    private fun confirmUpload(p: Picked) {
        if (act.isDestroyed || act.isFinishing) return
        BandStorageManager.uploadProblem(if (p.tooBig) Long.MAX_VALUE else p.data.size.toLong(), p.name, emptySet(), 0L)?.takeIf { it == BandStorageManager.UploadProblem.EMPTY || it == BandStorageManager.UploadProblem.TOO_BIG }?.let {
            ui.setStatus(status, problemText(it, p.data.size.toLong()), true); return
        }
        picked = p
        AppDialog.Builder(act).setTitle(R.string.stm_upload_title).setMessage(act.getString(R.string.stm_upload_msg, p.name, BandSpace.size(p.data.size.toLong()), p.dir))
            .setPositiveButton(R.string.stm_upload_send) { _, _ -> upload() }.setNegativeButton(android.R.string.cancel) { _, _ -> picked = null }.show()
    }

    private fun problemText(pr: BandStorageManager.UploadProblem, size: Long, free: Long? = null, count: Int = 0): String = when (pr) {
        BandStorageManager.UploadProblem.EMPTY -> act.getString(R.string.stm_upload_empty)
        BandStorageManager.UploadProblem.TOO_BIG -> act.getString(R.string.stm_upload_big, BandSpace.size(BandStorageManager.UPLOAD_MAX.toLong()), if (size > BandStorageManager.UPLOAD_MAX) "over " + BandSpace.size(BandStorageManager.UPLOAD_MAX.toLong()) else BandSpace.size(size))
        BandStorageManager.UploadProblem.TOO_MANY -> act.getString(R.string.stm_upload_many, BandStorageManager.UPLOAD_FILES_MAX)
        BandStorageManager.UploadProblem.NO_SPACE -> act.getString(R.string.stm_upload_space, BandSpace.size(free ?: 0), BandSpace.size(BandStorageManager.UPLOAD_FREE_MARGIN), BandSpace.size(size))
        BandStorageManager.UploadProblem.SPACE_UNKNOWN -> act.getString(R.string.stm_upload_nospace_known)
    }

    /** MKUP (the band app creates the upload folder), read the target folder and the free space, check the limits, write, then read the folder again and compare the size. Into [Picked.dir]: [BandStorageManager.UPLOAD_DIR] or a folder below it. */
    private fun upload() {
        val p = picked ?: return; picked = null
        val target = p.dir + "/" + p.name
        job(p.dir, R.string.stm_uploading, transfer = true) { files, _ ->
            val pause = { ms: Long -> Thread.sleep(ms) }
            BandStorageManager.makeUploadDir(files::read, files::write, pause, seq.next())
            val before = BandStorageManager.list(files::read, files::write, pause, p.dir, seq::next)
            val free = runCatching { BandSpace.parse(files.read(BandSpace.PATH, BandSpace.MAX)) }.getOrNull()?.also { m -> BandStorageStore.saveSpace(act, m, System.currentTimeMillis()) }?.user?.free
            BandStorageManager.uploadProblem(p.data.size.toLong(), p.name, before.entries.filter { !it.dir }.map { it.name }.toSet(), free)?.let { throw BandStorageManager.Blocked(problemText(it, p.data.size.toLong(), free)) }
            val sent = act.getString(R.string.stm_uploading, p.name)
            files.write(target, p.data) { done, total -> BandLink.activity(); progress(done, total, sent) }
            val after = BandStorageManager.list(files::read, files::write, pause, p.dir, seq::next)
            keep(after); path = p.dir; justRead = true
            val got = after.entries.firstOrNull { it.name == p.name && !it.dir }?.size
            if (got != p.data.size.toLong()) throw BandStorageManager.Blocked(act.getString(R.string.stm_upload_check, got?.let { BandSpace.size(it) } ?: "0", BandSpace.size(p.data.size.toLong())))
            doneText = act.getString(R.string.stm_uploaded, p.name, BandSpace.size(p.data.size.toLong()), p.dir)
        }
    }

    private class Pending(val dir: String, val full: String, val name: String, val size: Long)
    private var pendingDownload: Pending? = null

    private fun confirmDownload(dir: String, e: BandStorageManager.Entry, full: String) {
        if (BandUiJobs.running || blocker() != null) return
        pendingDownload = Pending(dir, full, e.name, e.size)
        AppDialog.Builder(act).setTitle(R.string.stm_download_title).setMessage(act.getString(R.string.stm_download_msg, e.name, BandSpace.size(e.size), dir))
            .setPositiveButton(R.string.stm_download) { _, _ ->
                val i = android.content.Intent(android.content.Intent.ACTION_CREATE_DOCUMENT).apply {
                    addCategory(android.content.Intent.CATEGORY_OPENABLE)
                    type = android.webkit.MimeTypeMap.getSingleton().getMimeTypeFromExtension(e.name.substringAfterLast('.', "").lowercase()) ?: "application/octet-stream"
                    putExtra(android.content.Intent.EXTRA_TITLE, e.name)
                }
                try { act.startActivityForResult(i, PICK_SAVE) } catch (_: android.content.ActivityNotFoundException) { pendingDownload = null; ui.setStatus(status, act.getString(R.string.stm_upload_picker), true) }
            }.setNegativeButton(android.R.string.cancel) { _, _ -> pendingDownload = null }.show()
    }

    /** The save location was chosen: read the file from the band (the band keeps it), check the length, write it to [uri]. A failure removes the empty document again. */
    fun onSavePicked(uri: android.net.Uri) {
        val d = pendingDownload ?: return; pendingDownload = null
        val started = job(d.dir, R.string.stm_downloading, transfer = true) { files, _ ->
            val reading = act.getString(R.string.stm_downloading, d.name)
            val data = try { files.read(d.full, BandStorageManager.DOWNLOAD_MAX) { done, total -> BandLink.activity(); progress(done, total, reading) } }
                catch (t: Throwable) { discard(uri); throw t }
            if (data == null) { discard(uri); throw BandStorageManager.Blocked(act.getString(R.string.stm_download_missing)) }
            if (data.size.toLong() != d.size) { discard(uri); throw BandStorageManager.Blocked(act.getString(R.string.stm_download_short, BandSpace.size(data.size.toLong()), BandSpace.size(d.size))) }
            try { (act.contentResolver.openOutputStream(uri, "wt") ?: throw java.io.IOException("no output")).use { it.write(data) } }
            catch (t: Exception) { discard(uri); throw BandStorageManager.Blocked(act.getString(R.string.stm_download_write, t.message ?: t.javaClass.simpleName)) }
            doneText = act.getString(R.string.stm_downloaded, d.name, BandSpace.size(d.size))
        }
        if (!started) discard(uri)   // the job did not start (busy, no permission): do not leave an empty document behind
    }
    private fun discard(uri: android.net.Uri) { runCatching { android.provider.DocumentsContract.deleteDocument(act.contentResolver, uri) } }

    /** Asks for a name, then creates the folder inside [viewed] when it is in the upload tree, otherwise inside [BandStorageManager.UPLOAD_DIR] (created on the way, like an upload); one level at a time, at most [BandStorageManager.FOLDERS_MAX] per folder. */
    private fun askFolder(viewed: String) {
        if (BandUiJobs.running || blocker() != null) return
        val current = BandStorageManager.uploadTarget(viewed)
        if (!BandStorageManager.canMakeFolderIn(current)) { ui.setStatus(status, act.getString(R.string.stm_folder_deep, BandStorageManager.FOLDER_DEPTH_MAX), true); return }
        val input = android.widget.EditText(act).apply { hint = act.getString(R.string.stm_folder_hint); setSingleLine(); filters = arrayOf(android.text.InputFilter.LengthFilter(BandStorageManager.UPLOAD_NAME_MAX)) }
        AppDialog.Builder(act).setTitle(R.string.stm_folder_title).setMessage(act.getString(R.string.stm_folder_msg, current)).setView(input)
            .setPositiveButton(R.string.stm_folder_make) { _, _ -> makeFolder(current, input.text.toString()) }.setNegativeButton(android.R.string.cancel, null).show()
    }

    private fun makeFolder(current: String, typed: String) {
        val name = BandStorageManager.folderName(typed) ?: return
        val known = cache.get(current)?.listing?.entries.orEmpty()
        if (known.any { it.name == name }) { ui.setStatus(status, act.getString(R.string.stm_folder_exists, name), true); return }
        if (known.count { it.dir } >= BandStorageManager.FOLDERS_MAX) { ui.setStatus(status, act.getString(R.string.stm_folder_many, BandStorageManager.FOLDERS_MAX), true); return }
        val full = BandStorageManager.child(current, name)
        job(current, R.string.stm_folder_making) { files, _ ->
            val pause = { ms: Long -> Thread.sleep(ms) }
            if (current == BandStorageManager.UPLOAD_DIR) BandStorageManager.makeUploadDir(files::read, files::write, pause, seq.next())
            BandStorageManager.makeFolder(files::read, files::write, pause, full, seq.next())
            keep(BandStorageManager.list(files::read, files::write, pause, current, seq::next)); path = current; justRead = true
            doneText = act.getString(R.string.stm_folder_made, name)
        }
    }

    private var justRead = false
    private var sort = BandStorageManager.Sort.SIZE
    private var desc = true

    companion object { const val PICK = 47; const val PICK_SAVE = 48; private const val OWNER = "Storage manager"; private const val APP = "Storage manager"; private val cache = BandStorageManager.Cache()
        /** The device the last job worked on: its Advanced button gets the result glow. Kept here so a card rebuilt during the job still knows it. */
        private var jobRoot: String? = null
    }
}
