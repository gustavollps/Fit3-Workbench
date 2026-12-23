package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.view.View
import android.widget.TextView

/**
 * Setting "Fast commands over Bluetooth LE" (default on) and a small status card for [BleListenService]: the setting button,
 * running / link state, counters and the last command lines. The service keeps running when the screen is left; the card only
 * shows it (refreshed on open and every second while attached).
 */
class BleListenCard(private val act: Activity, private val ui: Ui) {
    fun build(): View {
        val state = ui.muted("")
        val lines: TextView = ui.muted("").apply { typeface = android.graphics.Typeface.MONOSPACE; textSize = 11f; setTextIsSelectable(true) }
        var notice = ""
        lateinit var root: View
        lateinit var toggle: android.widget.Button
        fun refresh() {
            val on = BleListenService.enabled(act)
            toggle.text = "Band commands over Bluetooth LE: " + if (on) "on" else "off"
            val run = when {
                !on -> "Stopped (setting off)."
                BleListenService.active && BleListenService.linked -> "Running, band link up."
                BleListenService.active -> "Running, band link down (reconnecting)."
                else -> "Not running."
            }
            val counts = BleListenProbe.serviceCounts()
            state.text = listOf(notice.ifEmpty { run },
                "Notifications ${BleListenProbe.notifications}, commands run ${BleCommandRoute.executed}, dropped ${BleCommandRoute.dropped}, " +
                    "ignored ${BleListenProbe.ignoredFrames}, repeats ${BleListenProbe.duplicateFrames}" + if (counts.isEmpty()) "" else " ($counts)").joinToString("\n")
            val t = BleListenProbe.commandText()
            if (lines.text.toString() != t) lines.text = t
        }
        val timer = object : Runnable { override fun run() { refresh(); root.postDelayed(this, 1000) } }
        toggle = ui.secondary("") {
            val turnOn = !BleListenService.enabled(act)
            if (turnOn && !BleListenService.permitted(act)) {
                act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); notice = "Allow Nearby devices, then switch it on again."
            } else {
                notice = ""
                BleListenService.setEnabled(act, turnOn)
                if (turnOn && !BleListenService.active) notice = "Starting. If it stays stopped, open the app once more."
            }
            refresh()
        }
        val mode = ui.selector("Link method", listOf("Samsung style: no notification (default)", "Foreground service: with a notification"),
            { if (BleListenService.noForeground(act)) 0 else 1 }) { BleListenService.setNoForeground(act, it == 0); notice = "Restarting in the new mode."; refresh() }
        root = ui.column().apply {
            addView(ui.text("Commands over Bluetooth LE", 15f, bold = true))
            addView(ui.muted("The band sends Home controls, Map, Photo and WhatsApp commands over its Bluetooth LE link. The phone only listens (it writes nothing to the band). Samsung style holds the link like the Galaxy Wearable accessory service, without a notification; the foreground service keeps a small notification instead. Current band apps send their commands only this way. If commands stop while the app is in the background, choose the foreground service. Other traffic is only counted."))
            addView(ui.row(toggle)); addView(mode); addView(state); addView(lines)
        }
        root.addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
            override fun onViewAttachedToWindow(v: View) { refresh(); v.removeCallbacks(timer); v.postDelayed(timer, 1000) }
            override fun onViewDetachedFromWindow(v: View) { v.removeCallbacks(timer) }
        })
        refresh()
        return root
    }
}
