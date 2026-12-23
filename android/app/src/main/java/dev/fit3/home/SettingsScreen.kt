package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.view.View
import android.view.ViewGroup
import android.widget.*
import java.text.DateFormat
import java.util.Date

/**
 * Band settings, every section collapsed until tapped: permissions, keeping transfers in the background, the band link, the reply keyboard, photo, WhatsApp calls, data check, libraries, community,
 * and a collapsed Advanced section with the test tools (PC connection, safe ping, files probe, position test, route replay) and one status line.
 * [showMap] switches to the Map tab; [replay] starts the route replay there.
 */
class SettingsScreen(private val act: Activity, private val ui: Ui, private val showMap: () -> Unit, private val replay: () -> Unit, private val onBack: () -> Unit) {
    private val dataCheck = BandDataCheckCard(act, ui)
    private val libs = BandLibsCard(act, ui)
    private val firmware = FirmwareCard(act, ui)
    private val replyKeyboard = ReplyKeyboardSection(act, ui)
    /** The firmware picker's answer, forwarded by MainActivity. */
    fun onFirmwarePicked(uri: android.net.Uri) = firmware.onPicked(uri)
    private lateinit var permCard: LinearLayout
    private lateinit var permText: TextView
    private val permDialog = PermissionsDialog(act, ui) { if (::permCard.isInitialized) renderPermissions() }
    private lateinit var note: TextView
    private lateinit var notifState: TextView
    private lateinit var notifButton: Button
    private lateinit var notifSettings: Button
    private lateinit var notifStatus: TextView
    private lateinit var callLast: TextView
    private lateinit var callSeen: TextView
    private lateinit var receipt: TextView
    private lateinit var pcLink: TextView
    private lateinit var pcTask: TextView
    private lateinit var linkLine: TextView
    private lateinit var pcDetail: TextView
    private lateinit var probeText: TextView
    private lateinit var probeStart: Button
    private lateinit var probeStop: Button
    private lateinit var debug: Ui.Collapsible
    private lateinit var photoState: TextView
    private lateinit var photoStatus: TextView
    private lateinit var photoAllow: Button
    private lateinit var photoNotificationState: TextView
    private lateinit var photoNotificationAllow: Button
    private lateinit var column: android.widget.LinearLayout
    private lateinit var scrollView: android.widget.ScrollView
    private val listener: () -> Unit = { act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) render() } }

    fun build(): View {
        val (scroll, col) = ui.subScreen(act.getString(R.string.settings_screen_title), act.getString(R.string.settings_screen_subtitle), act.getString(R.string.tab_band)) { onBack() }
        column = col; scrollView = scroll
        // Permissions: exists only while something the app needs is not granted; re-checked on every visit.
        permText = ui.body("")
        permCard = section(R.string.perm_settings_title, permText, ui.secondary(act.getString(R.string.perm_check)) { permDialog.show() })
        col.addView(permCard)
        // Keep transfers in background.
        val keep = Switch(act).apply {
            text = act.getString(R.string.app_open_title); textSize = 15f; setTextColor(ui.color(R.color.text)); isChecked = AppOpenPolicy.dontOpenIfRunning(act)
            setOnCheckedChangeListener { _, on -> AppOpenPolicy.setDontOpenIfRunning(act, on) }
        }
        col.addView(section(R.string.app_open_section, keep, ui.muted(act.getString(R.string.app_open_hint)).apply { setPadding(0, ui.dp(12), 0, 0) }))
        // Band connection notification: the state and one button.
        notifState = ui.body(""); notifStatus = ui.status()
        notifButton = ui.secondary("") { toggleNotification() }
        notifSettings = ui.secondary(act.getString(R.string.band_notification_settings)) {
            runCatching { act.startActivity(Intent(android.provider.Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(android.provider.Settings.EXTRA_APP_PACKAGE, act.packageName)) }
                .onFailure { ui.setStatus(notifStatus, act.getString(R.string.band_notification_settings_manual), true) }
        }
        col.addView(section(R.string.band_notif_title, BleListenCard(act, ui).build(), notifState, ui.row(notifButton), notifSettings, notifStatus))   // Band link: BLE commands (docs/ble-reserved-seq-probe.md) and the notification
        // Reply keyboard: which installed app "Write reply" opens (docs/reply-keyboard.md).
        col.addView(replyKeyboard.build())
        // Band photo: the media permission the Photo app's request needs, and a send without the band's button.
        val photoSize = ui.selector(act.getString(R.string.photo_size_title), listOf(act.getString(R.string.photo_size_small), act.getString(R.string.photo_size_normal), act.getString(R.string.photo_size_large)),
            { PhotoRequests.size(act) }) { PhotoRequests.setSize(act, it) }
        val qualityValue = ui.text("", 15f, ui.accentText, bold = true)
        val qualitySlider = SeekBar(act).apply {
            max = PhotoQuality.MAX - PhotoQuality.MIN
            progress = PhotoQuality.get(act) - PhotoQuality.MIN
        }
        fun showQuality(quality: Int) {
            qualityValue.text = act.getString(R.string.photo_quality_value, quality)
            qualitySlider.contentDescription = act.getString(R.string.photo_quality_accessibility, quality)
        }
        showQuality(PhotoQuality.get(act))
        qualitySlider.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                val quality = value + PhotoQuality.MIN
                showQuality(quality)
                if (fromUser) PhotoQuality.set(act, quality)
            }
            override fun onStartTrackingTouch(bar: SeekBar?) {}
            override fun onStopTrackingTouch(bar: SeekBar?) {}
        })
        val photoQuality = ui.column().apply {
            setPadding(0, ui.dp(12), 0, 0)
            addView(ui.titleRow(ui.text(act.getString(R.string.photo_quality_title), 15f), null, qualityValue))
            addView(qualitySlider)
            addView(ui.muted(act.getString(R.string.photo_quality_hint)))
        }
        photoNotificationState = ui.body("")
        photoNotificationAllow = ui.secondary(act.getString(R.string.photo_notification_access)) {
            runCatching { act.startActivity(Intent(android.provider.Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS)) }
                .onFailure { ui.setStatus(photoStatus, act.getString(R.string.photo_notification_settings_error), true) }
        }
        photoState = ui.body(""); photoStatus = ui.status()
        photoAllow = ui.secondary(act.getString(R.string.photo_allow)) { act.requestPermissions(arrayOf(PhotoRequests.permission()), 4) }
        val photoSend = ui.secondary(act.getString(R.string.photo_send)) { PhotoRequests.handle(act); ui.setStatus(photoStatus, act.getString(R.string.photo_sending)) }
        val photoMore = ui.collapsible(act.getString(R.string.photo_more), ui.muted(act.getString(R.string.photo_size_hint)).apply { setPadding(0, ui.dp(6), 0, 0) })
        col.addView(section(R.string.photo_title, photoState, photoNotificationState, photoNotificationAllow, photoSize.apply { (layoutParams as? ViewGroup.MarginLayoutParams)?.topMargin = ui.dp(8) }, photoQuality, ui.row(photoAllow, photoSend), photoStatus, photoMore.view))
        // Caller name (WhatsApp and phone calls): the caller's name to the band's call screen, and a test notification with it (docs/android.md "Caller name").
        fun callSwitch(label: Int, checked: Boolean, set: (Boolean) -> Unit) = Switch(act).apply {
            text = act.getString(label); textSize = 15f; setTextColor(ui.color(R.color.text)); isChecked = checked
            setOnCheckedChangeListener { _, on ->
                set(on)
                if (on && !WhatsAppPhotos.enabled(act)) PermissionPrompt.ask(act, AppPermissions.Need.NOTIFICATION_ACCESS, R.string.wa_call_need_access)
                if (on && !PhoneCalls.allowed(act)) PermissionPrompt.ask(act, AppPermissions.Need.CALLS, R.string.wa_call_need_phone)
            }
        }
        val callName = callSwitch(R.string.wa_call_switch, CallNameLink.enabled(act)) { CallNameLink.setEnabled(act, it) }
        val callTest = callSwitch(R.string.wa_call_test_switch, CallNotice.enabled(act)) { CallNotice.setEnabled(act, it) }
        callLast = ui.muted("")
        callSeen = ui.muted("")
        renderCallName()
        col.addView(section(R.string.wa_call_section, callName, ui.muted(act.getString(R.string.wa_call_hint)).apply { setPadding(0, ui.dp(12), 0, 0) },
            callSeen.apply { setPadding(0, ui.dp(6), 0, 0) }, callLast.apply { setPadding(0, ui.dp(6), 0, 0) }, callTest.apply { setPadding(0, ui.dp(12), 0, 0) },
            ui.muted(act.getString(R.string.wa_call_test_hint)).apply { setPadding(0, ui.dp(6), 0, 0) }))
        // Check band data: a read-only resync of everything the app remembers about the band.
        col.addView(dataCheck.build())
        col.addView(libs.build())
        // Community: other developers' repositories with more apps and features for the band.
        val communityLinks = listOf(
            R.string.community_toolkit to "https://github.com/yksen/fit3-toolkit",
            R.string.community_z4hida1i to "https://github.com/z4hida1i",
            R.string.community_musicalista to "https://github.com/Musicalista",
            R.string.community_games to "https://github.com/Mihot7/fit3-toolkit-games",
            R.string.community_fit3app to "https://github.com/yuriyurin/Fit3-App")
        col.addView(section(R.string.community_title, ui.muted(act.getString(R.string.community_hint)),
            *communityLinks.map { (label, url) -> ui.secondary(act.getString(label)) {
                runCatching { act.startActivity(Intent(Intent.ACTION_VIEW, android.net.Uri.parse(url))) }
            }.apply { layoutParams = LinearLayout.LayoutParams(-2, -2).apply { topMargin = ui.dp(10) } } }.toTypedArray()))
        // Advanced: the test tools, one status line under them.
        note = ui.status()
        pcLink = ui.text("", 14f)
        linkLine = ui.muted("").apply { setPadding(0, ui.dp(4), 0, 0) }
        pcTask = ui.text("", 14f).apply { setPadding(0, ui.dp(4), 0, 0) }
        pcDetail = ui.muted("").apply { setPadding(0, ui.dp(4), 0, 0); typeface = android.graphics.Typeface.MONOSPACE; textSize = 12f }
        receipt = ui.muted(BandProof.status(act)).apply { setPadding(0, ui.dp(4), 0, 0) }
        probeText = ui.status()
        probeStart = ui.secondary(act.getString(R.string.pos_probe_start)) { startPosProbe() }
        probeStop = ui.secondary(act.getString(R.string.pos_probe_stop)) { PosProbeJob.stop() }
        fun tool(label: Int, onClick: () -> Unit) = ui.secondary(act.getString(label), onClick).apply { layoutParams = LinearLayout.LayoutParams(-2, -2).apply { topMargin = ui.dp(10) } }
        val tools = ui.column().apply {
            addView(ui.muted(act.getString(R.string.debug_hint)).apply { setPadding(0, 0, 0, ui.dp(10)) })
            addView(ui.text(act.getString(R.string.band_pc_title), 15f, bold = true)); addView(pcLink); addView(linkLine); addView(pcTask); addView(pcDetail)
            // The test tools are grouped in one collapsed section; the firmware flash comes below it, behind a red button.
            addView(ui.collapsible(act.getString(R.string.adv_tests_title),
                tool(R.string.band_ping_post) { ping() }, receipt,
                tool(R.string.band_probe) { runProbe() },
                probeStart.apply { layoutParams = LinearLayout.LayoutParams(-2, -2).apply { topMargin = ui.dp(10) } },
                probeStop.apply { layoutParams = LinearLayout.LayoutParams(-2, -2).apply { topMargin = ui.dp(10) } }, probeText,
                tool(R.string.pos_feed_replay) { replay(); showMap() },
                note).view.apply { setPadding(0, ui.dp(10), 0, 0) })
            addView(firmware.build())
        }
        debug = ui.sectionCollapsible(act.getString(R.string.debug_title), tools)
        col.addView(ui.sectionCard(debug))
        render(); renderPc(); renderPhoto(); renderPermissions()
        return scroll
    }

    /** A settings section: its title row folds the content; collapsed until tapped. */
    private fun section(title: Int, vararg views: View): LinearLayout = ui.sectionCard(ui.sectionCollapsible(act.getString(title), *views))

    private fun toggleNotification() {
        if (Notifications.active(act)) {
            Notifications.setActive(act, false); WorkAdmission.cancel(act); act.getSystemService(android.app.NotificationManager::class.java).cancel(1)
            ui.setStatus(notifStatus, act.getString(R.string.band_removed))
        } else if (needsNotificationPermission()) {
            act.requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 1); ui.setStatus(notifStatus, act.getString(R.string.band_grant_notifications_controls))
        } else runCatching { Notifications.show(act) }
            .onSuccess { ui.setStatus(notifStatus, act.getString(R.string.band_controls_posted)) }
            .onFailure { ui.setStatus(notifStatus, act.getString(R.string.band_controls_unavailable), true) }
        NoticeRecovery.reconcile(act)
        renderNotification()
    }

    private fun renderNotification() {
        val health = NoticeRecovery.health(act)
        notifState.text = act.getString(when (health) {
            NoticeRecovery.Health.DISABLED -> R.string.band_notif_off
            NoticeRecovery.Health.BLOCKED -> R.string.band_notif_blocked
            NoticeRecovery.Health.MISSING -> R.string.band_notif_restoring
            NoticeRecovery.Health.ACTIVE -> R.string.band_notif_on
        })
        notifButton.text = act.getString(if (Notifications.active(act)) R.string.band_remove else R.string.band_try_controls)
        notifSettings.visibility = if (health == NoticeRecovery.Health.BLOCKED) View.VISIBLE else View.GONE
    }

    private fun ping() {
        if (needsNotificationPermission()) { act.requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 1); ui.setStatus(note, act.getString(R.string.band_grant_notifications_ping)); return }
        runCatching { BandProof.post(act) }.onSuccess { receipt.text = BandProof.status(act); ui.setStatus(note, act.getString(R.string.band_ping_posted)) }
            .onFailure { ui.setStatus(note, act.getString(R.string.band_ping_unavailable), true) }
    }

    /** scripts/band-install brings this screen up to show the PC connection. */
    fun showDebug() {
        debug.expand()
        // Priority for the PC tool: the Advanced panel (PC connection first) moves to the top, right under the header.
        val panel = debug.view.parent as View
        if (column.indexOfChild(panel) != 2) { column.removeView(panel); column.addView(panel, 2) }
        scrollView.post { scrollView.scrollTo(0, 0) }
        renderPc()
    }
    fun showFirmware() {
        debug.expand()
        val target = firmware.open()
        scrollView.post {
            val rect = android.graphics.Rect()
            target.getDrawingRect(rect)
            scrollView.offsetDescendantRectToMyCoords(target, rect)
            scrollView.smoothScrollTo(0, rect.top)
        }
    }
    private var shownMissing: List<AppPermissions.Need>? = null
    /** Shows the section only while a permission is missing; a change also removes the notifications of what was granted. */
    fun renderPermissions() {
        if (!::permCard.isInitialized) return
        val missing = AppPermissions.missing(act)
        if (missing != shownMissing) { shownMissing = missing; PermissionPrompt.clearGranted(act, missing) }
        permCard.visibility = if (missing.isEmpty()) View.GONE else View.VISIBLE
        permText.text = act.getString(R.string.perm_missing, missing.joinToString(", ") { act.getString(PermissionsDialog.titleOf(it)).lowercase() })
    }
    /** A permission notification was tapped: scroll to the section and open its pop-up with that button blinking. */
    fun showPermissions(need: AppPermissions.Need) {
        renderPermissions()
        scrollView.post { scrollView.scrollTo(0, 0) }
        if (AppPermissions.missing(act).isNotEmpty()) permDialog.show(need)
    }
    /** A feature found [need] missing while the app is on screen: the pop-up over whatever tab is shown (refreshed, not reopened, if already open). */
    fun promptPermission(need: AppPermissions.Need) {
        renderPermissions()
        if (need in AppPermissions.missing(act)) permDialog.show(need)
    }
    fun onPermissionsResult() { renderPermissions(); permDialog.refresh() }
    fun start() { renderPermissions(); PosProbeJob.listeners.add(listener); BandLink.listeners.add(listener); firmware.start(); replyKeyboard.start(); render() }
    fun stop() { PosProbeJob.listeners.remove(listener); BandLink.listeners.remove(listener); firmware.stop(); replyKeyboard.stop() }
    /** Once a second while the app is resumed. */
    fun tick() { if (::receipt.isInitialized) { receipt.text = BandProof.status(act); renderPc(); renderNotification(); renderPhoto(); renderCallName(); renderPermissions(); if (permDialog.showing) permDialog.refresh(); firmware.tick() } }

    private fun renderCallName() {
        val time = java.text.SimpleDateFormat("HH:mm:ss", java.util.Locale.ROOT)
        callSeen.visibility = if (CallNameLink.enabled(act) || CallNotice.enabled(act)) View.VISIBLE else View.GONE
        val seen = CallCapture.shared.last
        val at = seen?.let { "${time.format(java.util.Date(it.atMs))} (${if (it.phone) "phone" else "WhatsApp"})" }
        callSeen.text = when {
            seen == null -> act.getString(R.string.wa_call_seen_none)
            !seen.incoming -> act.getString(R.string.wa_call_seen_other, at, seen.callType?.toString() ?: "-", seen.category ?: "-", if (seen.fullScreen) "yes" else "no")
            seen.name == null -> act.getString(R.string.wa_call_seen_no_name, at)
            else -> act.getString(R.string.wa_call_seen, at, seen.name, seen.source.name.lowercase())
        }
        val last = CallNameLink.last
        callLast.visibility = if (last == null) View.GONE else View.VISIBLE
        if (last == null) return
        val result = act.getString(when (last.result) {
            CallNameLink.Result.DELIVERED -> R.string.wa_call_delivered
            CallNameLink.Result.BUSY -> R.string.wa_call_busy
            CallNameLink.Result.NOT_CONNECTED -> R.string.wa_call_not_connected
        })
        callLast.text = act.getString(R.string.wa_call_last, time.format(java.util.Date(last.atMs)), result)
    }

    private fun renderPhoto() {
        val ok = PhotoRequests.allowed(act)
        photoState.text = act.getString(if (ok) R.string.photo_allowed else R.string.photo_denied)
        photoAllow.visibility = if (ok) View.GONE else View.VISIBLE
        val enabled = WhatsAppPhotos.enabled(act)
        photoNotificationState.text = act.getString(if (enabled) R.string.photo_notification_enabled else R.string.photo_notification_disabled)
        photoNotificationAllow.visibility = if (!enabled) View.VISIBLE else View.GONE
        val last = PhotoRequests.lastResult
        if (!PhotoRequests.running.get() && last.isNotEmpty()) ui.setStatus(photoStatus, act.getString(R.string.photo_last, last), !last.startsWith("OK"))
    }

    private fun render() {
        renderNotification()
        val pr = PosProbeJob.running
        if (PosProbeJob.text.isNotEmpty() || pr) ui.setStatus(probeText, PosProbeJob.text)
        ui.enable(probeStart, !pr)
        probeStop.visibility = if (pr) View.VISIBLE else View.GONE
        if (pr) act.window.addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
    }

    /** The PC connection card and the keep-screen-on flag; called every second while the screen is resumed. */
    private fun renderPc() {
        linkLine.text = BandLink.statusLine()
        val now = System.currentTimeMillis(); val last = BandInstallService.lastContact(act); val ended = BandInstallService.sessionEnded(act)
        val active = BandInstallService.active.isNotEmpty()
        when (PcLink.link(now, last, ended)) {
            PcLink.Link.CONNECTED -> { pcLink.text = act.getString(R.string.band_pc_connected, ((now - last) / 1000).toInt()); pcLink.setTextColor(ui.color(R.color.success)) }
            PcLink.Link.IDLE -> { pcLink.text = act.getString(R.string.band_pc_idle, DateFormat.getTimeInstance(DateFormat.SHORT).format(Date(last))); pcLink.setTextColor(ui.color(R.color.text_secondary)) }
            PcLink.Link.NEVER -> { pcLink.text = act.getString(R.string.band_pc_never); pcLink.setTextColor(ui.color(R.color.text_secondary)) }
        }
        val r = BandInstallService.log(act).status(null, BandInstallService.activeTasks())
        if (r == null) { pcTask.text = act.getString(R.string.band_pc_no_task); pcDetail.text = ""; pcDetail.visibility = View.GONE }
        else {
            pcTask.text = act.getString(R.string.band_pc_task, r.action.lowercase(), r.state.name.lowercase(), DateFormat.getTimeInstance(DateFormat.MEDIUM).format(Date(r.started)))
            pcTask.setTextColor(when (r.state) { TaskState.DONE -> ui.color(R.color.success); TaskState.FAILED, TaskState.REJECTED, TaskState.INTERRUPTED -> ui.color(R.color.danger); else -> ui.color(R.color.text) })
            pcDetail.text = r.detail; pcDetail.visibility = if (r.detail.isEmpty()) View.GONE else View.VISIBLE
        }
        if (PcLink.keepScreenOn(now, last, ended, active)) act.window.addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        else if (!PosProbeJob.running) act.window.clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
    }

    private fun needsNotificationPermission() = android.os.Build.VERSION.SDK_INT >= 33 && act.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED

    private fun startPosProbe() {
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); ui.setStatus(probeText, act.getString(R.string.map_allow_nearby)); return
        }
        if (SyncRunner.isRunning() || MapJob.phase == MapJob.Phase.SENDING || PosFeedJob.running) { ui.setStatus(probeText, BandLink.busyText(act.getString(R.string.map_send_busy)), true); return }
        PosProbeJob.start(act, 300)
    }

    private fun runProbe() {
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2)
            ui.show(note, act.getString(R.string.band_allow_nearby_probe)); return
        }
        if (SyncRunner.isRunning()) { ui.show(note, act.getString(R.string.sync_running)); return }
        try {
            ui.show(note, act.getString(R.string.band_probing))
            Execution.worker.execute {
                val lines = runCatching { BandProbe.run(act) }.getOrElse { listOf(act.getString(R.string.probe_failed, "${it.javaClass.simpleName}: ${it.message}")) }
                act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) ui.show(note, lines.joinToString("\n")) }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) { ui.show(note, act.getString(R.string.busy)) }
    }
}
