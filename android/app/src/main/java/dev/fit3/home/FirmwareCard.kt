package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.text.Editable
import android.text.TextWatcher
import android.view.View
import android.widget.*
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Settings > Advanced > Firmware update. Pick a firmware version, choose its package file, satisfy the requirements (permissions, battery optimization removed,
 * the user's own confirmations, typing FLASH) and start [FirmwareFlashService]. The package is copied into the app's private folder and checked by
 * [FirmwarePackage] before the button can enable; the service checks it again. Public releases include the exact catalogued stock and latest custom packages;
 * builds without those assets and older packages retain the file picker. Preparing a bundled file never uploads or installs it.
 * [MainActivity] forwards the picker's answer to [onPicked].
 */
class FirmwareCard(private val act: Activity, private val ui: Ui) {
    companion object { const val PICK = 42 }

    /** The chosen file after its checks: [info] set = valid, [error] set = rejected, both null = being checked. */
    private class Staged(val info: FirmwarePackage.Info?, val error: String?, val file: File)

    private var staged: Staged? = null
    @Volatile private var checking = false
    private var selected = 0                                         // the newest listed build until the user picks another version
    private val bundledFiles by lazy { runCatching { act.assets.list("firmware").orEmpty().toSet() }.getOrDefault(emptySet()) }
    private lateinit var version: TextView
    private lateinit var chooseFile: Button
    private lateinit var versionStatus: TextView
    private lateinit var fileStatus: TextView
    private lateinit var fileDetails: TextView
    private lateinit var needed: TextView
    private lateinit var progress: ProgressBar
    private lateinit var progressText: TextView
    private lateinit var lastText: TextView
    private lateinit var start: Button
    private lateinit var sendUpdate: Button
    private lateinit var verifiedText: TextView
    private lateinit var stop: Button
    private lateinit var removeFile: Button
    private lateinit var grantNearby: Button
    private lateinit var grantNotifications: Button
    private lateinit var removeBatteryOpt: Button
    private lateinit var setupProbe: Button
    private lateinit var setupProbeStatus: TextView
    @Volatile private var probingSetup = false
    private lateinit var batteryHint: TextView
    private lateinit var cVersion: CheckBox
    private lateinit var cCharger: CheckBox
    private lateinit var cRisk: CheckBox
    private lateinit var typed: EditText
    private val listener: () -> Unit = { act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) render() } }

    fun build(): View {
        val options = FirmwareCatalog.ENTRIES.map {
            (if (it.file in bundledFiles) act.getString(R.string.fw_included) + " · " else if (FirmwareFlashService.storedFile(act, it).isFile) "● " else "") + "${it.file}: ${it.summary}"
        }
        version = ui.selector(act.getString(R.string.fw_version_title), options, { selected }) {
            // A dialog opened before a job started must not change the selection midway through its checks.
            if (!checking && !FirmwareJob.running.get()) { selected = it; resetConfirmations(); useStored(it); render() }
        }
        versionStatus = ui.muted("")
        fileStatus = ui.body("").apply { setPadding(0, ui.dp(8), 0, 0) }
        fileDetails = ui.muted("")
        grantNearby = ui.secondary(act.getString(R.string.fw_allow_nearby)) { act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2) }
        grantNotifications = ui.secondary(act.getString(R.string.fw_allow_notifications)) { act.requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 1) }
        removeBatteryOpt = ui.secondary(act.getString(R.string.fw_remove_battery_opt)) { requestBatteryExemption() }
        setupProbeStatus = ui.muted("")
        setupProbe = ui.secondary(act.getString(R.string.fw_setup_probe)) { probeSetup() }
        batteryHint = ui.muted(act.getString(R.string.fw_battery_hint)).apply { setPadding(0, ui.dp(6), 0, 0) }
        removeFile = ui.secondary(act.getString(R.string.fw_remove_file)) { discardStaged() }
        chooseFile = ui.secondary(act.getString(R.string.fw_choose_file)) { pick() }
        fun check(label: Int) = CheckBox(act).apply { text = act.getString(label); textSize = 14f; setTextColor(ui.color(R.color.text)); setOnCheckedChangeListener { _, _ -> render() } }
        cVersion = check(R.string.fw_confirm_version); cCharger = check(R.string.fw_confirm_charger); cRisk = check(R.string.fw_confirm_risk)
        typed = ui.input(act.getString(R.string.fw_type_flash)).apply { addTextChangedListener(object : TextWatcher {
            override fun afterTextChanged(s: Editable?) { render() }
            override fun beforeTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
            override fun onTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
        }) }
        needed = ui.muted("").apply { setPadding(0, ui.dp(8), 0, 0) }
        progress = ProgressBar(act, null, android.R.attr.progressBarStyleHorizontal).apply { max = 100; visibility = View.GONE }
        progressText = ui.body("")
        lastText = ui.muted("").apply { setPadding(0, ui.dp(8), 0, 0) }
        start = ui.primary(act.getString(R.string.fw_start)) { startFlash() }
        sendUpdate = ui.primary(act.getString(R.string.fw_send_update)) { sendUpdateCommand() }.apply { background = ui.rounded(ui.color(R.color.danger_strong), 22); setTextColor(0xFFFFFFFF.toInt()) }
        verifiedText = ui.body("").apply { setPadding(0, ui.dp(8), 0, 0) }
        stop = ui.secondary(act.getString(R.string.fw_stop)) { FirmwareFlashService.stop(act) }
        val body = ui.column().apply {
            addView(ui.muted(act.getString(R.string.fw_hint)))
            addView(ui.text(act.getString(R.string.fw_warning), 13f, ui.color(R.color.danger)).apply { setPadding(0, ui.dp(8), 0, ui.dp(8)) })
            addView(ui.collapsible(act.getString(R.string.fw_setup_title), ui.muted(act.getString(R.string.fw_setup_steps)), setupProbe, setupProbeStatus).view)
            addView(ui.text(act.getString(R.string.fw_requirements), 15f, bold = true))
            addView(ui.row(grantNearby, grantNotifications, removeBatteryOpt)); addView(batteryHint)
            addView(ui.text(act.getString(R.string.fw_step_package), 15f, bold = true).apply { setPadding(0, ui.dp(12), 0, 0) })
            addView(version); addView(versionStatus)
            addView(ui.row(chooseFile, removeFile)); addView(fileStatus)
            addView(ui.text(act.getString(R.string.fw_step_confirm), 15f, bold = true).apply { setPadding(0, ui.dp(12), 0, 0) })
            addView(cVersion); addView(cCharger); addView(cRisk); addView(typed)
            addView(needed); addView(progress); addView(progressText); addView(ui.row(start, stop)); addView(verifiedText); addView(sendUpdate); addView(lastText)
            addView(ui.collapsible(act.getString(R.string.fw_details), fileDetails, ui.muted(act.getString(R.string.fw_pc_hint)).apply { setPadding(0, ui.dp(6), 0, 0) }).view)
        }
        // A staged copy left from an earlier run is checked again, so the screen shows what the service will use.
        val kept = FirmwareFlashService.stagedFile(act)
        if (FirmwareCatalog.ENTRIES[selected].file in bundledFiles) useStored(selected)
        else if (kept.isFile) checkStaged(kept)
        else listOf(selected) .plus(FirmwareCatalog.ENTRIES.indices).firstOrNull { FirmwareFlashService.storedFile(act, FirmwareCatalog.ENTRIES[it]).isFile }?.let { selected = it; useStored(it) }
        render()
        // A red button first; a tap opens the details below it.
        body.visibility = View.GONE
        val open = ui.primary(act.getString(R.string.fw_open_closed)) {}.apply {
            background = ui.rounded(ui.color(R.color.danger_strong), 22); setTextColor(0xFFFFFFFF.toInt()); textSize = 16f; minHeight = ui.dp(52); minimumHeight = ui.dp(52)
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(10) }
            setOnClickListener { val show = body.visibility != View.VISIBLE; body.visibility = if (show) View.VISIBLE else View.GONE; text = act.getString(if (show) R.string.fw_open_opened else R.string.fw_open_closed) }
        }
        return ui.column().apply { addView(open); addView(body.apply { setPadding(0, ui.dp(10), 0, 0) }) }
    }

    fun start() { FirmwareJob.listeners.add(listener); render() }
    fun stop() { FirmwareJob.listeners.remove(listener) }
    /** Once a second while the app is resumed. */
    fun tick() { if (::needed.isInitialized) render() }

    /** Included packages are hash-checked and copied off the UI thread, then pass the same full validation as picked files. */
    private fun useStored(index: Int) {
        val entry = FirmwareCatalog.ENTRIES.getOrNull(index) ?: return
        val f = FirmwareFlashService.storedFile(act, entry)
        if (FirmwareJob.running.get() || checking) return
        staged = null
        if (entry.file !in bundledFiles) {
            if (f.isFile) checkStaged(f)
            return
        }
        checking = true; render()
        Thread({
            val outcome = try {
                val file = BundledFirmware.stage(entry, f.parentFile!!, openAsset = { name -> act.assets.open(name) })
                    ?: throw java.io.IOException("Bundled firmware is missing")
                validate(file)
            } catch (e: Exception) { Staged(null, e.message ?: e.javaClass.simpleName, f) }
            act.runOnUiThread {
                checking = false; staged = outcome
                if (!act.isDestroyed) render()
            }
        }, "firmware-bundled").start()
    }

    private fun probeSetup() {
        if (probingSetup || FirmwareJob.running.get()) return
        probingSetup = true
        setupProbeStatus.text = act.getString(R.string.fw_setup_testing)
        render()
        Thread({
            val result = runCatching { BandLink.probeSetup(act.applicationContext) }
            act.runOnUiThread {
                probingSetup = false
                if (!act.isDestroyed && !act.isFinishing) {
                    setupProbeStatus.text = result.fold(
                        { act.getString(R.string.fw_setup_ok, it) },
                        { act.getString(R.string.fw_setup_failed, it.message ?: it.javaClass.simpleName) }
                    )
                    render()
                }
            }
        }, "firmware-setup-probe").start()
    }

    private fun requestBatteryExemption() {
        val direct = Intent(android.provider.Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:${act.packageName}"))
        runCatching { act.startActivity(direct) }.onFailure {
            runCatching { act.startActivity(Intent(android.provider.Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS)) }
        }
    }

    private fun pick() {
        if (FirmwareJob.running.get() || checking) return
        val i = Intent(Intent.ACTION_OPEN_DOCUMENT).apply { addCategory(Intent.CATEGORY_OPENABLE); type = "*/*" }
        try { act.startActivityForResult(i, PICK) } catch (_: android.content.ActivityNotFoundException) { fileStatus.text = act.getString(R.string.fw_picker_unavailable) }
    }

    /** The picker's answer: copy into the private folder (size capped, hashed on the way), then check it off the main thread. */
    fun onPicked(uri: Uri) {
        if (FirmwareJob.running.get() || checking) return
        checking = true; staged = null; resetConfirmations(); render()
        Thread({
            val target = FirmwareFlashService.stagedFile(act); val tmp = File(target.parentFile, "staged.tmp")
            val result = runCatching {
                act.contentResolver.openInputStream(uri)!!.use { input -> tmp.outputStream().use { out ->
                    val buf = ByteArray(64 * 1024); var total = 0L
                    while (true) { val n = input.read(buf); if (n < 0) break; total += n; if (total > FirmwarePackage.MAX_SIZE) throw FirmwarePackage.FirmwareException("the file is over ${FirmwarePackage.MAX_SIZE shr 20} MB: not a firmware package"); out.write(buf, 0, n) }
                } }
                if (!tmp.renameTo(target)) { target.delete(); if (!tmp.renameTo(target)) throw java.io.IOException("could not keep the file") }
                target
            }
            val outcome = result.fold({ validate(it) }, { Staged(null, it.message ?: it.javaClass.simpleName, target) })
            if (outcome.info == null) { tmp.delete(); FirmwareFlashService.stagedFile(act).delete() }
            act.runOnUiThread { checking = false; staged = outcome; if (!act.isDestroyed) render() }
        }, "firmware-pick").start()
    }

    private fun checkStaged(file: File) {
        checking = true
        Thread({ val s = validate(file); if (s.info == null && file == FirmwareFlashService.stagedFile(act)) file.delete(); act.runOnUiThread { checking = false; staged = s; if (!act.isDestroyed) render() } }, "firmware-check").start()
    }

    private fun validate(file: File): Staged = try {
        Staged(FirmwarePackage.validate(file.readBytes()), null, file)
    } catch (e: FirmwarePackage.FirmwareException) { Staged(null, e.message, file) } catch (e: Exception) { Staged(null, e.message ?: e.javaClass.simpleName, file) } catch (e: OutOfMemoryError) { Staged(null, "not enough memory to check the package", file) }

    private fun discardStaged() {
        if (FirmwareJob.running.get() || checking) return
        FirmwareFlashService.stagedFile(act).delete(); staged = null; resetConfirmations(); render()
    }

    private fun startFlash() {
        val info = staged?.info ?: return
        val file = staged?.file ?: return
        if (probingSetup || FirmwareRequirements.missing(inputs(forUpdate = false)).isNotEmpty() || mismatch(info) != null) { render(); return }
        val task = "fw-" + SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        try { FirmwareFlashService.start(act, task, file, info.sha256, startUpdate = false) }
        catch (e: Exception) { lastText.text = act.getString(R.string.fw_file_bad, e.message ?: e.javaClass.simpleName); return }
        render()
    }

    /** Step two: only the update command, for the package verified on the band. Needs every confirmation and FLASH, afresh each time. */
    private fun sendUpdateCommand() {
        if (probingSetup || FirmwareJob.running.get() || !FirmwareCatalog.verifiedSelectionMatches(selected, FirmwareFlashService.verified(act)?.sha256, checking) ||
            FirmwareRequirements.missing(inputs(forUpdate = true)).isNotEmpty()) { render(); return }
        val task = "fw-" + SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        try { FirmwareFlashService.startUpdateCommand(act, task) }
        catch (e: Exception) { lastText.text = act.getString(R.string.fw_file_bad, e.message ?: e.javaClass.simpleName); return }
        resetConfirmations()
        render()
    }

    private fun resetConfirmations() {
        typed.setText(""); cVersion.isChecked = false; cCharger.isChecked = false; cRisk.isChecked = false
    }

    private fun mismatch(info: FirmwarePackage.Info): String? {
        val want = FirmwareCatalog.ENTRIES.getOrNull(selected) ?: return null
        return if (info.known?.sha256 == want.sha256) null else act.getString(R.string.fw_file_wrong, info.known?.file ?: "an unlisted package", want.file)
    }

    /** [forUpdate] false = the upload step (needs the phone-side checks and a valid chosen package only: nothing is installed); true = the update command (the package is the verified upload, plus every confirmation and FLASH). */
    private fun inputs(forUpdate: Boolean = false): FirmwareRequirements.Inputs {
        val info = staged?.info
        val base = FirmwareFlashService.phoneInputs(act)
        return if (forUpdate) base.copy(packageValid = FirmwareCatalog.verifiedSelectionMatches(selected, FirmwareFlashService.verified(act)?.sha256, checking), confirmedVersion = cVersion.isChecked, confirmedCharger = cCharger.isChecked,
            confirmedRisk = cRisk.isChecked, typedFlash = typed.text.toString())
        else base.copy(packageValid = info != null && mismatch(info) == null)
    }

    private fun render() {
        if (!::needed.isInitialized) return
        val running = FirmwareJob.running.get()
        version.isEnabled = !running && !checking
        ui.enable(chooseFile, !running && !checking)
        val s = staged; val info = s?.info
        val sel = FirmwareCatalog.ENTRIES.getOrNull(selected)
        versionStatus.text = if (sel != null && !sel.patched) act.getString(R.string.fw_stock_warning) else ""
        versionStatus.visibility = if (versionStatus.text.isEmpty()) View.GONE else View.VISIBLE
        fileStatus.text = when {
            checking -> act.getString(R.string.fw_checking_file)
            s?.error != null -> act.getString(R.string.fw_file_bad, s.error)
            info != null -> mismatch(info) ?: info.known?.let { act.getString(R.string.fw_file_known, it.file) } ?: act.getString(R.string.fw_file_unknown)
            else -> act.getString(R.string.fw_no_file)
        }
        fileDetails.text = if (info != null) act.getString(R.string.fw_file_ok, FirmwarePackage.VERSION, info.size, info.components, info.sha256.take(16)) else ""
        fileDetails.visibility = if (info != null) View.VISIBLE else View.GONE
        fileStatus.setTextColor(ui.color(if (s?.error != null || (info != null && mismatch(info) != null)) R.color.danger else R.color.text_secondary))
        val inp = inputs(); val missing = FirmwareRequirements.missing(inp)
        val ver = FirmwareFlashService.verified(act)
        val verifiedSelection = FirmwareCatalog.verifiedSelectionMatches(selected, ver?.sha256, checking)
        val missingUpdate = FirmwareRequirements.missing(inputs(forUpdate = true))
        grantNearby.visibility = if (inp.nearbyPermission) View.GONE else View.VISIBLE
        grantNotifications.visibility = if (inp.notificationPermission) View.GONE else View.VISIBLE
        removeBatteryOpt.visibility = if (inp.batteryOptimizationRemoved) View.GONE else View.VISIBLE
        batteryHint.visibility = removeBatteryOpt.visibility
        val shown = if (verifiedSelection) missingUpdate else missing        // only the matching verified upload can proceed to installation
        needed.text = if (shown.isEmpty()) act.getString(R.string.fw_ready) else act.getString(R.string.fw_still_needed) + "\n" + shown.joinToString("\n") { "• $it" }
        needed.setTextColor(ui.color(if (shown.isEmpty()) R.color.success else R.color.text_secondary))
        ui.enable(setupProbe, !running && !probingSetup)
        ui.enable(start, !running && !checking && !probingSetup && missing.isEmpty())
        verifiedText.visibility = if (verifiedSelection && !running) View.VISIBLE else View.GONE
        if (ver != null) verifiedText.text = act.getString(R.string.fw_verified, ver.label.ifEmpty { "package" }, ver.sha256.take(12), SimpleDateFormat("d MMM HH:mm", Locale.US).format(Date(ver.at)))
        sendUpdate.visibility = if (verifiedSelection && !running) View.VISIBLE else View.GONE
        ui.enable(sendUpdate, verifiedSelection && !running && !probingSetup && missingUpdate.isEmpty())
        ui.enable(removeFile, !running && !checking && FirmwareFlashService.stagedFile(act).isFile)
        removeFile.visibility = if (FirmwareFlashService.stagedFile(act).isFile) View.VISIBLE else View.GONE
        listOf<View>(cVersion, cCharger, cRisk, typed).forEach { it.isEnabled = !running && !checking }
        start.visibility = if (running) View.GONE else View.VISIBLE
        stop.visibility = if (running) View.VISIBLE else View.GONE
        ui.enable(stop, FirmwareJob.stoppable && !FirmwareJob.stopRequested.get())
        progress.visibility = if (running) View.VISIBLE else View.GONE; progress.progress = FirmwareJob.percent
        progressText.text = if (running) FirmwareJob.text else ""; progressText.visibility = if (running) View.VISIBLE else View.GONE
        val last = FirmwareFlashService.flashLog(act).latest(BandInstallService.activeTasks())
        lastText.text = if (running || last == null) "" else act.getString(R.string.fw_last, "${last.outcome.name.lowercase()}, ${last.label.ifEmpty { last.sha256.take(12) }}. ${last.detail}")
        lastText.visibility = if (lastText.text.isEmpty()) View.GONE else View.VISIBLE
    }
}
