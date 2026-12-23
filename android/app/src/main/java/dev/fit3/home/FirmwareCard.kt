package dev.fit3.home

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.provider.OpenableColumns
import android.provider.Settings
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
 * [FirmwarePackage] before the button can enable; the service checks it again. The stock rollback package is bundled; other packages are supplied by the user.
 * [MainActivity] forwards the picker's answer to [onPicked].
 */
class FirmwareCard(private val act: Activity, private val ui: Ui) {
    companion object { const val PICK = 42 }

    /** The chosen file after its checks: [info] set = valid, [error] set = rejected, both null = being checked. */
    private class Staged(val info: FirmwarePackage.Info?, val error: String?, val file: File, val sourceName: String? = null)

    private var staged: Staged? = null
    @Volatile private var checking = false
    private lateinit var panel: View
    private lateinit var openButton: Button
    private lateinit var content: View
    private lateinit var versionStatus: TextView
    private lateinit var fileStatus: TextView
    private lateinit var fileDetails: TextView
    private lateinit var needed: TextView
    private lateinit var storageStatus: TextView
    private lateinit var progress: ProgressBar
    private lateinit var progressText: TextView
    private lateinit var lastText: TextView
    private lateinit var start: Button
    private lateinit var sendUpdate: Button
    private lateinit var hashCheck: Button
    private lateinit var hashHint: TextView
    private lateinit var verifiedText: TextView
    private lateinit var stop: Button
    private lateinit var stockButton: Button
    private lateinit var chooseButton: Button
    private lateinit var grantNearby: Button
    private lateinit var grantNotifications: Button
    private lateinit var removeBatteryOpt: Button
    private lateinit var setupBluetooth: Button
    private lateinit var setupSystemApps: Button
    private lateinit var setupProbe: Button
    private lateinit var setupProbeStatus: TextView
    private lateinit var modeGroup: RadioGroup
    private lateinit var modeStock: RadioButton
    private lateinit var stockBox: View
    @Volatile private var probingSetup = false
    private lateinit var batteryHint: TextView
    private lateinit var cFirstInstall: CheckBox
    private var setupTestedAddress: String? = null
    private lateinit var cSpace: CheckBox
    private lateinit var cPhone: CheckBox
    private lateinit var confirmHeading: TextView
    private lateinit var cVersion: CheckBox
    private lateinit var cCharger: CheckBox
    private lateinit var cRisk: CheckBox
    private lateinit var typed: EditText
    private val listener: () -> Unit = { act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) render() } }

    fun build(): View {
        stockButton = ui.secondary("Choose stock firmware") { chooseStock() }
        chooseButton = ui.secondary(act.getString(R.string.fw_choose_file)) { pick() }
        versionStatus = ui.muted("")
        fileStatus = ui.body("").apply { setPadding(0, ui.dp(8), 0, 0) }
        fileDetails = ui.muted("")
        grantNearby = ui.secondary(act.getString(R.string.fw_allow_nearby)) { act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2) }
        grantNotifications = ui.secondary(act.getString(R.string.fw_allow_notifications)) { act.requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 1) }
        removeBatteryOpt = ui.secondary(act.getString(R.string.fw_remove_battery_opt)) { requestBatteryExemption() }
        setupBluetooth = ui.secondary(act.getString(R.string.setup_bluetooth)) { openSetupSystemSettings(act, Settings.ACTION_BLUETOOTH_SETTINGS) }
        setupSystemApps = ui.secondary(act.getString(R.string.setup_system_apps)) { openSetupSystemSettings(act, Settings.ACTION_APPLICATION_SETTINGS) }
        setupProbeStatus = ui.muted("")
        setupProbe = ui.secondary(act.getString(R.string.fw_setup_probe)) { probeSetup() }
        batteryHint = ui.muted(act.getString(R.string.fw_battery_hint)).apply { setPadding(0, ui.dp(6), 0, 0) }
        fun check(label: Int) = CheckBox(act).apply { text = act.getString(label); textSize = 14f; setTextColor(ui.color(R.color.text)); setOnCheckedChangeListener { _, _ -> render() } }
        cSpace = CheckBox(act).apply { textSize = 14f; setOnCheckedChangeListener { _, _ -> render() } }
        cFirstInstall = check(R.string.fw_first_install_confirm).apply {
            setOnCheckedChangeListener { _, _ -> cSpace.isChecked = false; render() }
        }
        cPhone = CheckBox(act).apply { textSize = 14f; setOnCheckedChangeListener { _, _ -> render() } }
        cVersion = check(R.string.fw_confirm_version); cCharger = check(R.string.fw_confirm_charger); cRisk = check(R.string.fw_confirm_risk)
        typed = ui.input(act.getString(R.string.fw_type_flash)).apply { addTextChangedListener(object : TextWatcher {
            override fun afterTextChanged(s: Editable?) { render() }
            override fun beforeTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
            override fun onTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
        }) }
        storageStatus = ui.body("")
        needed = ui.muted("").apply { setPadding(0, ui.dp(8), 0, 0) }
        progress = ProgressBar(act, null, android.R.attr.progressBarStyleHorizontal).apply { max = 100; visibility = View.GONE }
        progressText = ui.body("")
        lastText = ui.muted("").apply { setPadding(0, ui.dp(8), 0, 0) }
        start = ui.primary(act.getString(R.string.fw_start)) { startFlash() }
        sendUpdate = ui.primary(act.getString(R.string.fw_send_update)) { sendUpdateCommand() }.apply { background = ui.rounded(ui.color(R.color.danger_strong), 22); setTextColor(0xFFFFFFFF.toInt()) }
        hashCheck = ui.secondary(act.getString(R.string.fw_hash_check)) { hashCheckNow() }
        hashHint = ui.muted(act.getString(R.string.fw_hash_hint))
        verifiedText = ui.body("").apply { setPadding(0, ui.dp(8), 0, 0) }
        stop = ui.secondary(act.getString(R.string.fw_stop)) { FirmwareFlashService.stop(act) }
        val modeUpdate = RadioButton(act).apply { id = View.generateViewId(); text = act.getString(R.string.fw_mode_update); textSize = 14f; setTextColor(ui.color(R.color.text)) }
        modeStock = RadioButton(act).apply { id = View.generateViewId(); text = act.getString(R.string.fw_mode_stock); textSize = 14f; setTextColor(ui.color(R.color.text)) }
        // The safe default is the update path: it always needs the Storage manager reading. First installation is chosen deliberately.
        modeGroup = RadioGroup(act).apply {
            addView(modeUpdate); addView(modeStock); this.check(modeUpdate.id)
            setOnCheckedChangeListener { _, _ -> if (!modeStock.isChecked) cFirstInstall.isChecked = false; render() }
        }
        stockBox = ui.outlinedBox().apply {
            addView(ui.text("", 17f, ui.color(R.color.text), bold = true).apply { text = styledGuideText(ui, act.getString(R.string.fw_setup_title)); setPadding(0, 0, 0, ui.dp(8)) })
            addView(ui.muted("").apply { text = styledGuideText(ui, act.getString(R.string.fw_setup_steps)) })
            addView(setupBluetooth); addView(setupSystemApps); addView(setupProbe); addView(setupProbeStatus)
            addView(cFirstInstall)
        }
        val body = ui.column().apply {
            addView(ui.muted(act.getString(R.string.fw_hint)))
            addView(ui.text(act.getString(R.string.fw_storage_warning), 17f, ui.color(R.color.danger), bold = true).apply { setPadding(0, ui.dp(12), 0, ui.dp(12)) })
            addView(storageStatus)
            addView(ui.text(act.getString(R.string.fw_warning), 13f, ui.color(R.color.danger)).apply { setPadding(0, ui.dp(8), 0, ui.dp(8)) })
            addView(ui.text(act.getString(R.string.fw_mode_title), 15f, bold = true).apply { setPadding(0, ui.dp(8), 0, 0) })
            addView(modeGroup)
            addView(stockBox)
            addView(ui.text(act.getString(R.string.fw_requirements), 15f, bold = true))
            addView(ui.row(grantNearby, grantNotifications, removeBatteryOpt)); addView(batteryHint)
            addView(ui.text(act.getString(R.string.fw_step_package), 15f, bold = true).apply { setPadding(0, ui.dp(12), 0, 0) })
            addView(ui.row(stockButton).apply { gravity = android.view.Gravity.CENTER_HORIZONTAL }); addView(versionStatus)
            addView(chooseButton); addView(fileStatus)
            confirmHeading = ui.text("Confirm before upload", 15f, bold = true).apply { setPadding(0, ui.dp(12), 0, 0) }; addView(confirmHeading)
            addView(cSpace); addView(cPhone); addView(cVersion); addView(cCharger); addView(cRisk); addView(typed)
            addView(needed); addView(progress); addView(progressText); addView(ui.row(start, stop)); addView(hashCheck); addView(hashHint); addView(verifiedText); addView(sendUpdate); addView(lastText)
            addView(ui.collapsible(act.getString(R.string.fw_details), fileDetails, ui.muted(act.getString(R.string.fw_pc_hint)).apply { setPadding(0, ui.dp(6), 0, 0) }).view)
        }
        // A staged copy left from an earlier run is checked again, so the screen shows what the service will use.
        val kept = FirmwareFlashService.stagedFile(act)
        if (kept.isFile) checkStaged(kept)
        render()
        // A red button first; a tap opens the details below it.
        body.visibility = View.GONE
        val open = ui.primary(act.getString(R.string.fw_open_closed)) {}.apply {
            background = ui.rounded(ui.color(R.color.danger_strong), 22); setTextColor(0xFFFFFFFF.toInt()); textSize = 16f; minHeight = ui.dp(52); minimumHeight = ui.dp(52)
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(10) }
            setOnClickListener { val show = body.visibility != View.VISIBLE; body.visibility = if (show) View.VISIBLE else View.GONE; text = act.getString(if (show) R.string.fw_open_opened else R.string.fw_open_closed) }
        }
        openButton = open; content = body
        return ui.column().apply { addView(open); addView(body.apply { setPadding(0, ui.dp(10), 0, 0) }); panel = this }
    }

    fun open(): View {
        if (content.visibility != View.VISIBLE) openButton.performClick()
        return panel
    }

    fun start() { FirmwareJob.listeners.add(listener); render() }
    fun stop() { FirmwareJob.listeners.remove(listener) }
    /** Once a second while the app is resumed. */
    fun tick() { if (::needed.isInitialized) render() }

    /** Copy the bundled rollback package into the same checked staging slot as a picked file. */
    private fun chooseStock() {
        if (FirmwareJob.running.get() || checking) return
        checking = true; staged = null; render()
        Thread({
            val target = FirmwareFlashService.stagedFile(act)
            val tmp = File(target.parentFile, "staged.tmp")
            val name = "stock-aza3.bin"
            val outcome = try {
                act.assets.open("firmware/$name").use { input -> tmp.outputStream().use { input.copyTo(it) } }
                if (!tmp.renameTo(target)) throw java.io.IOException("could not keep the file")
                val result = validate(target, name)
                if (result.info?.known?.file != name) throw java.io.IOException("bundled stock firmware fingerprint does not match")
                result
            } catch (e: Exception) { Staged(null, e.message ?: e.javaClass.simpleName, target, name) }
            val prefs = act.getSharedPreferences("firmware-selection", android.content.Context.MODE_PRIVATE)
            if (outcome.info == null) { tmp.delete(); target.delete(); prefs.edit().clear().apply() }
            else prefs.edit().putString("name", name).putString("sha", outcome.info.sha256).apply()
            checking = false; staged = outcome
            act.runOnUiThread { if (!act.isDestroyed) render() }
        }, "firmware-stock").start()
    }

    @SuppressLint("MissingPermission")
    private fun singleBandAddress(): String? = runCatching { BandLink.bands(act).singleOrNull()?.address }.getOrNull()

    private fun probeSetup() {
        if (probingSetup || FirmwareJob.running.get()) return
        setupTestedAddress = null
        if (!FirmwareFlashService.phoneInputs(act).nearbyPermission) {
            setupProbeStatus.text = act.getString(R.string.fw_setup_nearby_first)
            return
        }
        val address = singleBandAddress()
        if (address == null) {
            setupProbeStatus.text = act.getString(R.string.fw_setup_one_band)
            return
        }
        probingSetup = true
        setupProbeStatus.text = act.getString(R.string.fw_setup_testing)
        render()
        Thread({
            val result = runCatching { BandLink.probeSetup(act.applicationContext) }
            act.runOnUiThread {
                probingSetup = false
                if (!act.isDestroyed && !act.isFinishing) {
                    setupTestedAddress = address.takeIf { result.isSuccess && singleBandAddress() == address }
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
        val i = Intent(Intent.ACTION_OPEN_DOCUMENT).apply { addCategory(Intent.CATEGORY_OPENABLE); type = "*/*" }
        try { act.startActivityForResult(i, PICK) } catch (_: android.content.ActivityNotFoundException) { fileStatus.text = act.getString(R.string.fw_picker_unavailable) }
    }

    /** The picker's answer: copy into the private folder (size capped, hashed on the way), then check it off the main thread. */
    fun onPicked(uri: Uri) {
        if (FirmwareJob.running.get() || checking) return
        checking = true; staged = null; render()
        Thread({
            val target = FirmwareFlashService.stagedFile(act); val tmp = File(target.parentFile, "staged.tmp")
            val name = runCatching { act.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
                if (c.moveToFirst()) c.getString(0) else null
            } }.getOrNull()?.takeIf { it.isNotBlank() } ?: "Selected file"
            val result = runCatching {
                act.contentResolver.openInputStream(uri)!!.use { input -> tmp.outputStream().use { out ->
                    val buf = ByteArray(64 * 1024); var total = 0L
                    while (true) { val n = input.read(buf); if (n < 0) break; total += n; if (total > FirmwarePackage.MAX_SIZE) throw FirmwarePackage.FirmwareException("the file is over ${FirmwarePackage.MAX_SIZE shr 20} MB: not a firmware package"); out.write(buf, 0, n) }
                } }
                if (!tmp.renameTo(target)) { target.delete(); if (!tmp.renameTo(target)) throw java.io.IOException("could not keep the file") }
                target
            }
            val outcome = result.fold({ validate(it, name) }, { Staged(null, it.message ?: it.javaClass.simpleName, target, name) })
            val prefs = act.getSharedPreferences("firmware-selection", android.content.Context.MODE_PRIVATE)
            if (outcome.info == null) { tmp.delete(); FirmwareFlashService.stagedFile(act).delete(); prefs.edit().clear().apply() }
            else prefs.edit().putString("name", name).putString("sha", outcome.info.sha256).apply()
            checking = false; staged = outcome
            act.runOnUiThread { if (!act.isDestroyed) render() }
        }, "firmware-pick").start()
    }

    private fun checkStaged(file: File) {
        checking = true
        Thread({
            var s = validate(file)
            if (s.info != null && file == FirmwareFlashService.stagedFile(act)) {
                val prefs = act.getSharedPreferences("firmware-selection", android.content.Context.MODE_PRIVATE)
                if (prefs.getString("sha", null) == s.info.sha256) s = Staged(s.info, null, file, prefs.getString("name", null))
            } else if (s.info != null) s = Staged(s.info, null, file, file.name)
            if (s.info == null && file == FirmwareFlashService.stagedFile(act)) file.delete()
            checking = false; staged = s; act.runOnUiThread { if (!act.isDestroyed) render() }
        }, "firmware-check").start()
    }

    private fun validate(file: File, sourceName: String? = null): Staged = try {
        Staged(FirmwarePackage.validate(file.readBytes()), null, file, sourceName)
    } catch (e: FirmwarePackage.FirmwareException) { Staged(null, e.message, file) } catch (e: Exception) { Staged(null, e.message ?: e.javaClass.simpleName, file) } catch (e: OutOfMemoryError) { Staged(null, "not enough memory to check the package", file) }

    private fun startFlash() {
        val info = staged?.info ?: return
        val file = staged?.file ?: return
        if (probingSetup || uploadMissing().isNotEmpty()) { render(); return }
        val firstInstallBand = if (cFirstInstall.isChecked) setupTestedAddress ?: return else null
        val warning = ui.text(act.getString(if (firstInstallBand != null) R.string.fw_first_install_dialog else R.string.fw_storage_dialog), 17f, ui.color(R.color.danger), bold = true).apply { setPadding(ui.dp(24), ui.dp(12), ui.dp(24), ui.dp(12)) }
        AppDialog.Builder(act).setTitle("Confirm band storage").setView(warning)
            .setNegativeButton(android.R.string.cancel, null)
            .setPositiveButton("I checked; upload") { _, _ ->
                if (probingSetup || uploadMissing().isNotEmpty() || staged?.info?.sha256 != info.sha256 ||
                    (if (cFirstInstall.isChecked) setupTestedAddress else null) != firstInstallBand) { render(); return@setPositiveButton }
                val task = "fw-" + SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
                try {
                    FirmwareFlashService.start(act, task, file, info.sha256, startUpdate = false, firstInstallBand = firstInstallBand)
                    cFirstInstall.isChecked = false; cSpace.isChecked = false; setupTestedAddress = null
                }
                catch (e: Exception) { lastText.text = act.getString(R.string.fw_file_bad, e.message ?: e.javaClass.simpleName) }
                render()
            }.show()
    }

    private fun uploadMissing(): List<String> = FirmwareRequirements.uploadMissing(inputs()) +
        (if (cFirstInstall.isChecked && !FirmwareRequirements.isSoleBand(setupTestedAddress, listOfNotNull(singleBandAddress()))) listOf(act.getString(R.string.fw_first_install_test_required)) else emptyList()) +
        (if (cSpace.isChecked) emptyList() else listOf(act.getString(if (cFirstInstall.isChecked) R.string.fw_first_install_confirm_missing else R.string.fw_storage_confirm_missing))) +
        (if (cPhone.isChecked) emptyList() else listOf("Confirm the phone battery."))

    /** Checks the package already on the band with the Storage manager's HASH op (no upload, no read-back); on a match the package counts as verified. */
    private fun hashCheckNow() {
        val info = staged?.info
        if (info == null || FirmwareJob.running.get() || probingSetup) { render(); return }
        val task = "fw-" + SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        try { FirmwareFlashService.startHashVerify(act, task, info.sha256, info.size, info.known?.file ?: "unlisted package") }
        catch (e: Exception) { lastText.text = act.getString(R.string.fw_file_bad, e.message ?: e.javaClass.simpleName); return }
        render()
    }

    /** Step two: only the update command, for the package verified on the band. Needs every confirmation and FLASH, afresh each time. */
    private fun sendUpdateCommand() {
        val verified = FirmwareFlashService.verified(act)
        if (probingSetup || verified == null || !FirmwareRequirements.matchesVerifiedSelection(staged?.info?.sha256, verified.sha256) || FirmwareRequirements.missing(inputs(forUpdate = true)).isNotEmpty()) { render(); return }
        val task = "fw-" + SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(Date())
        try { FirmwareFlashService.startUpdateCommand(act, task) }
        catch (e: Exception) { lastText.text = act.getString(R.string.fw_file_bad, e.message ?: e.javaClass.simpleName); return }
        typed.setText(""); cVersion.isChecked = false; cCharger.isChecked = false; cRisk.isChecked = false
        render()
    }

    /** [forUpdate] false = the upload step (needs the phone-side checks and a valid chosen package only: nothing is installed); true = the update command (the package is the verified upload, plus every confirmation and FLASH). */
    private fun inputs(forUpdate: Boolean = false): FirmwareRequirements.Inputs {
        val info = staged?.info
        val base = FirmwareFlashService.phoneInputs(act)
        return if (forUpdate) base.copy(packageValid = FirmwareFlashService.verified(act) != null, confirmedVersion = cVersion.isChecked, confirmedCharger = cCharger.isChecked,
            confirmedRisk = cRisk.isChecked, typedFlash = typed.text.toString())
        else base.copy(packageValid = info != null, firstInstall = cFirstInstall.isChecked)
    }

    private fun render() {
        if (!::needed.isInitialized) return
        val running = FirmwareJob.running.get()
        val s = staged; val info = s?.info
        versionStatus.text = if (info?.known?.let { !it.patched } == true) act.getString(R.string.fw_stock_warning) else ""
        versionStatus.visibility = if (versionStatus.text.isEmpty()) View.GONE else View.VISIBLE
        fileStatus.text = when {
            checking -> act.getString(R.string.fw_checking_file)
            s?.error != null -> act.getString(R.string.fw_file_bad, s.error)
            info != null -> "Package ready: ${s.sourceName ?: info.known?.file ?: "Previously selected file"}\n" +
                (info.known?.let { "Recognized: ${it.file}" } ?: "Unlisted package: structural checks passed; its origin is not verified.")
            else -> act.getString(R.string.fw_no_file)
        }
        fileDetails.text = if (info != null) act.getString(R.string.fw_file_ok, FirmwarePackage.VERSION, info.size, info.components, info.sha256.take(16)) else ""
        fileDetails.visibility = if (info != null) View.VISIBLE else View.GONE
        fileStatus.setTextColor(ui.color(if (s?.error != null) R.color.danger else R.color.text_secondary))
        val inp = inputs(); val missing = uploadMissing()
        storageStatus.text = if (inp.firstInstall) act.getString(R.string.fw_first_install_storage_status) else
            inp.bandFreeBytes?.let { "Last band storage reading: ${BandSpace.size(it)} free (measurement age unknown)." }
                ?: act.getString(R.string.fw_storage_no_reading)
        val ver = FirmwareFlashService.verified(act)
        val installMode = ver != null && FirmwareRequirements.matchesVerifiedSelection(info?.sha256, ver.sha256)
        confirmHeading.text = if (installMode) "Confirm before installation" else "Confirm before upload"
        val phoneOk = inp.phoneBatteryPercent >= FirmwareRequirements.MIN_PHONE_BATTERY
        val spaceOk = inp.firstInstall || (inp.bandFreeBytes != null && inp.bandFreeBytes >= FirmwareRequirements.MIN_BAND_FREE)
        cPhone.text = "Phone battery: ${inp.phoneBatteryPercent}%. I confirm at least ${FirmwareRequirements.MIN_PHONE_BATTERY}%."
        cSpace.text = if (inp.firstInstall) act.getString(R.string.fw_first_install_space_confirm) else
            act.getString(R.string.fw_storage_confirm, inp.bandFreeBytes?.let { BandSpace.size(it) } ?: act.getString(R.string.fw_storage_not_read))
        cPhone.setTextColor(ui.color(if (phoneOk) R.color.text else R.color.danger))
        cSpace.setTextColor(ui.color(if (spaceOk) R.color.text else R.color.danger))
        listOf(cPhone, cSpace).forEach { it.visibility = if (installMode) View.GONE else View.VISIBLE }
        modeGroup.visibility = if (installMode) View.GONE else View.VISIBLE
        stockBox.visibility = if (installMode || !modeStock.isChecked) View.GONE else View.VISIBLE
        listOf<View>(cVersion, cCharger, cRisk, typed).forEach { it.visibility = if (installMode) View.VISIBLE else View.GONE }
        val missingUpdate = FirmwareRequirements.missing(inputs(forUpdate = true)) +
            if (ver != null && !FirmwareRequirements.matchesVerifiedSelection(info?.sha256, ver.sha256)) listOf("The selected file differs from the verified upload. Upload the selected file first, or clear the selection.") else emptyList()
        grantNearby.visibility = if (inp.nearbyPermission) View.GONE else View.VISIBLE
        grantNotifications.visibility = if (inp.notificationPermission) View.GONE else View.VISIBLE
        removeBatteryOpt.visibility = if (inp.batteryOptimizationRemoved) View.GONE else View.VISIBLE
        batteryHint.visibility = removeBatteryOpt.visibility
        fun requirements(title: String, items: List<String>) = title + if (items.isEmpty()) " Ready." else "\n" + items.joinToString("\n") { "• $it" }
        needed.visibility = if (running) View.GONE else View.VISIBLE
        needed.text = if (installMode) requirements("Send verified update:", missingUpdate) else requirements("Upload:", missing) + if (ver != null) "\n\n" + requirements("Send verified update:", missingUpdate) else ""
        needed.setTextColor(ui.color(if (if (installMode) missingUpdate.isEmpty() else missing.isEmpty()) R.color.success else R.color.text_secondary))
        ui.enable(setupBluetooth, !running && !probingSetup)
        ui.enable(setupSystemApps, !running && !probingSetup)
        ui.enable(setupProbe, !running && !probingSetup)
        ui.enable(start, !running && !checking && !probingSetup && missing.isEmpty())
        verifiedText.visibility = if (ver != null && !running) View.VISIBLE else View.GONE
        if (ver != null) verifiedText.text = act.getString(R.string.fw_verified, ver.label.ifEmpty { "package" }, ver.sha256.take(12), SimpleDateFormat("d MMM HH:mm", Locale.US).format(Date(ver.at)))
        hashCheck.visibility = if (info != null && !running) View.VISIBLE else View.GONE
        hashHint.visibility = hashCheck.visibility
        sendUpdate.visibility = if (ver != null && !running) View.VISIBLE else View.GONE
        ui.enable(sendUpdate, ver != null && !running && !probingSetup && missingUpdate.isEmpty())
        chooseButton.text = s?.sourceName ?: act.getString(R.string.fw_choose_file)
        ui.enable(chooseButton, !running && !checking)
        ui.enable(stockButton, !running && !checking)
        listOf<View>(cVersion, cCharger, cRisk, typed, cFirstInstall, cPhone, cSpace).forEach { it.isEnabled = !running }
        for (k in 0 until modeGroup.childCount) modeGroup.getChildAt(k).isEnabled = !running
        start.visibility = if (running || installMode) View.GONE else View.VISIBLE
        stop.visibility = if (running) View.VISIBLE else View.GONE
        ui.enable(stop, FirmwareJob.stoppable && !FirmwareJob.stopRequested.get())
        progress.visibility = if (running) View.VISIBLE else View.GONE; progress.progress = FirmwareJob.percent
        progressText.text = if (running) FirmwareJob.text else ""; progressText.visibility = if (running) View.VISIBLE else View.GONE
        val last = FirmwareFlashService.flashLog(act).latest(BandInstallService.activeTasks())
        lastText.text = if (running || last == null) "" else act.getString(R.string.fw_last, "${last.outcome.name.lowercase()}, ${last.label.ifEmpty { last.sha256.take(12) }}. ${last.detail}")
        lastText.visibility = if (lastText.text.isEmpty()) View.GONE else View.VISIBLE
    }
}
