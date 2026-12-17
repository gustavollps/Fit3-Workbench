package dev.fit3.home

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.view.View
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Toast

/** A user-managed checklist: ticking a step records progress, not proof of a band operation. */
class SetupGuide(
    private val act: Activity,
    private val ui: Ui,
    private val openSettings: () -> Unit,
    private val openFirmware: () -> Unit,
    private val openWearable: () -> Unit,
    private val requestPermissions: () -> Unit,
    private val requestLocation: () -> Unit,
    private val openAppPermissions: () -> Unit,
    private val requestBatteryExemption: () -> Unit,
    private val openApps: () -> Unit,
    private val enableNotification: () -> String,
    private val postPing: () -> String
) {
    private val prefs = act.getSharedPreferences("setup-guide", Activity.MODE_PRIVATE)

    fun showFirstTime() {
        if (!prefs.getBoolean("shown", false)) show()
    }

    fun show() {
        prefs.edit().putBoolean("shown", true).apply()
        val content = ui.column().apply { setPadding(ui.dp(20), ui.dp(8), ui.dp(20), ui.dp(8)) }
        content.addView(ui.body(act.getString(R.string.setup_intro)))
        val steps = listOf(R.string.setup_prepare, R.string.setup_firmware, R.string.setup_pair,
            R.string.setup_permissions, R.string.setup_apps, R.string.setup_notification, R.string.setup_test)
        lateinit var dialog: AlertDialog
        val pingStatus = ui.muted(BandProof.status(act)).apply { setPadding(0, ui.dp(8), 0, 0) }
        val notificationStatus = ui.muted("")
        val pingActionStatus = ui.muted("")
        fun action(label: Int, click: () -> Unit) {
            content.addView(ui.secondary(act.getString(label), click), LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = ui.dp(6) })
        }
        fun navigate(click: () -> Unit) { dialog.dismiss(); click() }
        steps.forEachIndexed { index, text ->
            val key = "step_$index"
            content.addView(CheckBox(act).apply {
                this.text = act.getString(text)
                textSize = 15f
                setTextColor(ui.color(R.color.text))
                setPadding(0, ui.dp(12), 0, ui.dp(12))
                isChecked = prefs.getBoolean(key, false)
                setOnCheckedChangeListener { _, checked -> prefs.edit().putBoolean(key, checked).apply() }
            }, LinearLayout.LayoutParams(-1, -2))
            when (index) {
                0 -> action(R.string.setup_permissions_button, requestPermissions)
                1 -> {
                    action(R.string.setup_bluetooth) { openSetupSystemSettings(act, Settings.ACTION_BLUETOOTH_SETTINGS) }
                    action(R.string.setup_system_apps) { openSetupSystemSettings(act, Settings.ACTION_APPLICATION_SETTINGS) }
                    action(R.string.setup_firmware_button) { navigate(openFirmware) }
                }
                2 -> action(R.string.setup_wearable_button) { navigate(openWearable) }
                3 -> {
                    action(R.string.setup_permissions_button, requestPermissions)
                    action(R.string.setup_permissions_settings, openAppPermissions)
                    action(R.string.setup_notification_access_button) {
                        runCatching { act.startActivity(Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS)) }
                            .onFailure { Toast.makeText(act, R.string.setup_action_unavailable, Toast.LENGTH_LONG).show() }
                    }
                    action(R.string.setup_battery_button, requestBatteryExemption)
                }
                4 -> action(R.string.setup_apps_button) { navigate(openApps) }
                5 -> {
                    action(R.string.setup_notification_button) { notificationStatus.text = enableNotification() }
                    content.addView(notificationStatus)
                    action(R.string.setup_wearable_button) { navigate(openWearable) }
                }
                6 -> {
                    action(R.string.setup_wearable_button) { navigate(openWearable) }
                    action(R.string.setup_ping_button) { pingActionStatus.text = postPing(); pingStatus.text = BandProof.status(act) }
                    content.addView(pingActionStatus)
                    content.addView(pingStatus)
                }
            }
            if (index == 3) {
                content.addView(CheckBox(act).apply {
                    this.text = act.getString(R.string.setup_map_location)
                    textSize = 15f
                    setTextColor(ui.color(R.color.text))
                    setPadding(0, ui.dp(12), 0, ui.dp(12))
                    isChecked = prefs.getBoolean("map_location", false)
                    setOnCheckedChangeListener { _, checked -> prefs.edit().putBoolean("map_location", checked).apply() }
                }, LinearLayout.LayoutParams(-1, -2))
                action(R.string.setup_location_button, requestLocation)
            }
            if (index < steps.lastIndex) {
                content.addView(View(act).apply { setBackgroundColor(ui.color(R.color.border_strong)) },
                    LinearLayout.LayoutParams(-1, ui.dp(1)).apply {
                        topMargin = ui.dp(12)
                        bottomMargin = ui.dp(4)
                    })
            }
        }
        content.addView(ui.body(act.getString(R.string.setup_optional)))
        val scroll = ScrollView(act).apply { addView(content) }
        dialog = AlertDialog.Builder(act).setTitle(R.string.setup_title).setView(scroll)
            .setPositiveButton(R.string.setup_close, null)
            .setNeutralButton(R.string.setup_open_settings) { _, _ -> openSettings() }
            .create()
        val handler = Handler(Looper.getMainLooper())
        val updatePing = object : Runnable {
            override fun run() {
                if (!dialog.isShowing) return
                pingStatus.text = BandProof.status(act)
                handler.postDelayed(this, 1000)
            }
        }
        dialog.setOnDismissListener { handler.removeCallbacks(updatePing) }
        dialog.show()
        handler.postDelayed(updatePing, 1000)
    }
}

/** Open only a system settings page; the user chooses whether to change anything. */
internal fun openSetupSystemSettings(act: Activity, action: String) {
    runCatching { act.startActivity(Intent(action)) }
        .onFailure { Toast.makeText(act, R.string.setup_action_unavailable, Toast.LENGTH_LONG).show() }
}
