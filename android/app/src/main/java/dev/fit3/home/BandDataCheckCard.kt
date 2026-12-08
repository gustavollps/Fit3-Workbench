package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.TextView
import java.text.DateFormat
import java.util.Date

/**
 * A small amber warning that shows while one of [sections] is flagged as possibly out of date ([DesyncStore]), with what is being done about it
 * ([DesyncPolicy.warning]). Hidden otherwise. It listens to the store and to the check job while it is on screen.
 */
class DesyncChip(private val act: Activity, private val ui: Ui, private val sections: Set<BandSection>) {
    val view: TextView = ui.text("", 13f, 0xFFFFCF73.toInt()).apply {
        background = ui.rounded(0xFF3A2E12.toInt(), 12); setPadding(ui.dp(12), ui.dp(8), ui.dp(12), ui.dp(8)); visibility = View.GONE
        layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(10); bottomMargin = ui.dp(4) }
    }
    private val listener: () -> Unit = { act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) refresh() } }

    init {
        view.addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
            override fun onViewAttachedToWindow(v: View) { DesyncStore.addListener(listener); BandDataCheckJob.listeners.add(listener); refresh() }
            override fun onViewDetachedFromWindow(v: View) { DesyncStore.removeListener(listener); BandDataCheckJob.listeners.remove(listener) }
        })
        refresh()
    }

    fun refresh() {
        val checking = if (BandDataCheckJob.running) BandDataCheckJob.sections else emptySet()
        val text = DesyncPolicy.warning(DesyncStore.state(act), sections, checking)
        view.text = text ?: ""
        view.visibility = if (text == null) View.GONE else View.VISIBLE
    }
}

/**
 * Settings card "Check band data": reads the real files behind everything the phone remembers about the band and replaces what it remembers with them
 * ([BandDataCheck]). Read only. The sections to check are ticked (all by default); progress shows in the band link banner at the top and in the result list.
 */
class BandDataCheckCard(private val act: Activity, private val ui: Ui) {
    private lateinit var check: Button
    private lateinit var cancel: Button
    private lateinit var status: TextView
    private lateinit var results: LinearLayout
    private val boxes = LinkedHashMap<BandSection, CheckBox>()
    private val listener: () -> Unit = { act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) render() } }

    fun build(): View {
        status = ui.status(); results = ui.column()
        check = ui.primary(act.getString(R.string.datacheck_button)) { start() }
        cancel = ui.secondary(act.getString(R.string.datacheck_cancel)) { BandDataCheckJob.cancel() }
        val list = ui.column().apply { setPadding(0, ui.dp(8), 0, 0) }
        BandSection.values().forEach { s ->
            val box = CheckBox(act).apply { text = s.title; textSize = 15f; setTextColor(ui.color(R.color.text)); isChecked = true; minHeight = ui.dp(40) }
            boxes[s] = box; list.addView(box)
        }
        val section = ui.sectionCollapsible(act.getString(R.string.datacheck_title), ui.body(act.getString(R.string.datacheck_body)),
            DesyncChip(act, ui, BandSection.values().toSet()).view, list, ui.row(check, cancel, gravity = Gravity.START), status, results)
        val card = ui.sectionCard(section)
        card.addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
            override fun onViewAttachedToWindow(v: View) { BandDataCheckJob.listeners.add(listener); render() }
            override fun onViewDetachedFromWindow(v: View) { BandDataCheckJob.listeners.remove(listener) }
        })
        render()
        return card
    }

    private fun start() {
        val which = boxes.filter { it.value.isChecked }.keys
        if (which.isEmpty()) { ui.setStatus(status, act.getString(R.string.datacheck_none_ticked), true); return }
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); ui.setStatus(status, act.getString(R.string.tiles_allow_nearby)); return
        }
        if (BandLink.busy && !BandDataCheckJob.running) { ui.setStatus(status, BandLink.busyText(act.getString(R.string.map_send_busy)), true); return }
        if (!BandDataCheckJob.start(act, which.toSet(), automatic = false)) ui.setStatus(status, act.getString(R.string.datacheck_running_already), true)
    }

    private fun render() {
        val running = BandDataCheckJob.running
        ui.enable(check, !running)
        boxes.values.forEach { it.isEnabled = !running }
        cancel.visibility = if (running) View.VISIBLE else View.GONE
        ui.enable(cancel, running && !BandDataCheckJob.stopping)
        if (running) {
            val pct = BandDataCheckJob.percent.takeIf { it >= 0 }?.let { " · $it%" } ?: ""
            val head = if (BandDataCheckJob.automatic) act.getString(R.string.datacheck_auto_running) else if (BandDataCheckJob.stopping) act.getString(R.string.datacheck_stopping) else BandDataCheckJob.message
            ui.bandResult(check, status, head + pct, Ui.Outcome.PENDING)
        } else if (BandDataCheckJob.message.isNotEmpty()) {
            val failed = BandDataCheckJob.message.startsWith("Some")
            ui.bandResult(check, status, BandDataCheckJob.message, if (failed) Ui.Outcome.FAIL else Ui.Outcome.OK)
        }
        results.removeAllViews()
        val last = BandDataCheckJob.lastResults(act)
        BandSection.values().forEach { s ->
            val r = last[s] ?: return@forEach
            val color = when (r.verdict) {
                BandDataCheck.Verdict.OK -> ui.color(R.color.band_ok)
                BandDataCheck.Verdict.FIXED -> ui.accentText
                BandDataCheck.Verdict.ATTENTION -> 0xFFFFCF73.toInt()
                BandDataCheck.Verdict.FAILED -> ui.color(R.color.danger_strong)
                BandDataCheck.Verdict.SKIPPED -> ui.color(R.color.text_secondary)
            }
            results.addView(ui.text("${s.title}: ${r.detail}", 14f, color).apply { setPadding(0, ui.dp(8), 0, 0) })
            results.addView(ui.muted(DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(Date(r.at))).apply { textSize = 12f })
        }
    }
}
