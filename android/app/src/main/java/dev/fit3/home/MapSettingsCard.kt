package dev.fit3.home

import android.app.Activity
import android.view.View
import android.widget.*
import dev.fit3.home.map.MapCfg

/** Settings sent with the band map, presented in the Map tab. */
class MapSettingsCard(private val act: Activity, private val ui: Ui) {
    private val store = MapStore(act)
    private var seenCfgRevision = MapJob.cfgRevision
    private var seenDataRevision = MapJob.cfgRevision
    private var cfgNote = ""
    private var updateControls: (() -> Unit)? = null
    private var updating = false
    private var preferredFields = 0
    private lateinit var cfgSend: Button
    private lateinit var cfgStatus: TextView
    private fun timeoutText(t: Int) = when { t == 0 -> act.getString(R.string.map_cfg_always); t < 60 -> act.getString(R.string.map_cfg_seconds, t); t == 60 -> act.getString(R.string.map_cfg_minute); else -> act.getString(R.string.map_cfg_minutes, t / 60) }

    fun build(): View {
        cfgStatus = ui.status()
        cfgSend = ui.primary(act.getString(R.string.map_cfg_send)) {
            if (SyncRunner.isRunning()) { cfgNote = act.getString(R.string.map_send_busy); render() } else { cfgNote = ""; preferredFields = 0; MapJob.sendConfig(act) }
        }
        val choices = MapCfg.CHOICES.toList()
        fun settingsChanged() { cfgNote = act.getString(R.string.map_cfg_unsent); render() }
        val timeout = ui.selector(act.getString(R.string.map_cfg_keep), choices.map { timeoutText(it) }, { choices.indexOf(store.screenTimeoutS).coerceAtLeast(0) }) { store.screenTimeoutS = choices[it]; settingsChanged() }
        val speedLabel = ui.text("", 15f, ui.accentText, bold = true)
        val paceLabel = ui.text("", 15f, ui.accentText, bold = true)
        val speed = SeekBar(act).apply { max = MapCfg.SPEED_SLIDER_MAX }
        // Both controls share a scale; pace runs in reverse.
        val pace = SeekBar(act).apply { max = MapCfg.SPEED_SLIDER_MAX }
        fun showSpeed(value: Int) {
            speedLabel.text = act.getString(R.string.map_cfg_speed_value, value / 10, value % 10)
            val seconds = MapCfg.paceSeconds(value)
            paceLabel.text = act.getString(R.string.map_cfg_pace_value, seconds / 60, seconds % 60)
            speed.contentDescription = act.getString(R.string.map_cfg_control_value, act.getString(R.string.map_cfg_speed), speedLabel.text)
            pace.contentDescription = act.getString(R.string.map_cfg_control_value, act.getString(R.string.map_cfg_pace), paceLabel.text)
            speed.progress = MapCfg.progressForSpeed(value)
            pace.progress = MapCfg.SPEED_SLIDER_MAX - speed.progress
        }
        speed.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                if (fromUser) { val v = MapCfg.speedForProgress(value); store.offlineSpeedTenths = v; showSpeed(v); settingsChanged() }
            }
            override fun onStartTrackingTouch(bar: SeekBar?) {}
            override fun onStopTrackingTouch(bar: SeekBar?) {}
        })
        pace.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                if (fromUser) { val v = MapCfg.speedForProgress(MapCfg.SPEED_SLIDER_MAX - value); store.offlineSpeedTenths = v; showSpeed(v); settingsChanged() }
            }
            override fun onStartTrackingTouch(bar: SeekBar?) {}
            override fun onStopTrackingTouch(bar: SeekBar?) {}
        })
        val savedSpeed = store.offlineSpeedTenths
        val selectableSpeed = MapCfg.selectableSpeed(savedSpeed)
        if (selectableSpeed != savedSpeed) {
            store.offlineSpeedTenths = selectableSpeed
            cfgNote = act.getString(R.string.map_cfg_unsent)
        }
        showSpeed(selectableSpeed)
        val strideLabel = ui.text("", 15f, ui.accentText, bold = true)
        val stride = SeekBar(act).apply {
            max = MapCfg.MAX_STRIDE - MapCfg.MIN_STRIDE; progress = store.offlineStrideCm - MapCfg.MIN_STRIDE
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                    val cm = value + MapCfg.MIN_STRIDE
                    strideLabel.text = act.getString(R.string.map_cfg_stride_value, cm)
                    bar?.contentDescription = act.getString(R.string.map_cfg_control_value, act.getString(R.string.map_cfg_stride), strideLabel.text)
                    if (fromUser) { store.offlineStrideCm = cm; settingsChanged() }
                }
                override fun onStartTrackingTouch(bar: SeekBar?) {}
                override fun onStopTrackingTouch(bar: SeekBar?) {}
            })
        }
        strideLabel.text = act.getString(R.string.map_cfg_stride_value, store.offlineStrideCm)
        stride.contentDescription = act.getString(R.string.map_cfg_control_value, act.getString(R.string.map_cfg_stride), strideLabel.text)
        fun sliderSection(title: Int, value: TextView, slider: SeekBar) = ui.column().apply {
            setPadding(0, ui.dp(14), 0, 0)
            addView(ui.titleRow(ui.text(act.getString(title), 15f), null, value))
            addView(slider)
        }
        val stepSettings = LinearLayout(act).apply {
            orientation = LinearLayout.VERTICAL
            addView(sliderSection(R.string.map_cfg_stride, strideLabel, stride))
            addView(ui.muted(act.getString(R.string.map_cfg_stride_hint)))
        }
        val timeSettings = LinearLayout(act).apply {
            orientation = LinearLayout.VERTICAL
            addView(sliderSection(R.string.map_cfg_speed, speedLabel, speed))
            addView(sliderSection(R.string.map_cfg_pace, paceLabel, pace))
            addView(ui.muted(act.getString(R.string.map_cfg_speed_hint)))
        }
        val mode = Switch(act).apply {
            text = act.getString(R.string.map_cfg_mode); textSize = 15f; setTextColor(ui.color(R.color.text))
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(16) }
            isChecked = store.offlineMode == MapCfg.MODE_STEPS
            fun showMode(on: Boolean) {
                stepSettings.visibility = if (on) View.VISIBLE else View.GONE
                timeSettings.visibility = if (on) View.GONE else View.VISIBLE
            }
            showMode(isChecked)
            setOnCheckedChangeListener { _, on ->
                if (!updating) { store.offlineMode = if (on) MapCfg.MODE_STEPS else MapCfg.MODE_TIME; settingsChanged() }
                showMode(on)
            }
        }
        val musicRouteOnly = Switch(act).apply {
            text = act.getString(R.string.map_cfg_music_route_only); textSize = 15f; setTextColor(ui.color(R.color.text))
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(16) }
            isChecked = store.musicRouteOnly
            setOnCheckedChangeListener { _, on -> if (!updating) { store.musicRouteOnly = on; settingsChanged() } }
        }
        // One list: off, every N percent, every N metres (pct, metres); metres win on the band when set.
        val alertChoices = MapCfg.ALERT_CHOICES.map { it to 0 } + MapCfg.ALERT_M_CHOICES.map { MapCfg.DEFAULT_ALERT_PCT to it }
        fun alertText(p: Int, m: Int) = when {
            m >= 1000 && m % 1000 == 0 -> act.getString(R.string.map_cfg_alert_km, m / 1000)
            m > 0 -> act.getString(R.string.map_cfg_alert_m, m)
            p == 0 -> act.getString(R.string.map_cfg_alert_off)
            else -> act.getString(R.string.map_cfg_alert_pct, p)
        }
        fun alertIndex() = (if (store.alertM != 0) alertChoices.indexOfFirst { it.second == store.alertM } else alertChoices.indexOfFirst { it.second == 0 && it.first == store.alertPct }).coerceAtLeast(0)
        val alertEvery = ui.selector(act.getString(R.string.map_cfg_alert_every), alertChoices.map { alertText(it.first, it.second) }, { alertIndex() }) {
            val (p, m) = alertChoices[it]
            if (m == 0) store.alertPct = p
            if (store.alertM != m) store.alertM = m
            settingsChanged()
        }
        val alertTimeLabel = ui.text("", 15f, ui.accentText, bold = true)
        val alertTime = SeekBar(act).apply {
            max = MapCfg.MAX_ALERT_S - MapCfg.MIN_ALERT_S; progress = store.alertS - MapCfg.MIN_ALERT_S
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(bar: SeekBar?, value: Int, fromUser: Boolean) {
                    val s = value + MapCfg.MIN_ALERT_S
                    alertTimeLabel.text = act.getString(R.string.map_cfg_alert_time_value, s)
                    bar?.contentDescription = act.getString(R.string.map_cfg_control_value, act.getString(R.string.map_cfg_alert_time), alertTimeLabel.text)
                    if (fromUser) { store.alertS = s; settingsChanged() }
                }
                override fun onStartTrackingTouch(bar: SeekBar?) {}
                override fun onStopTrackingTouch(bar: SeekBar?) {}
            })
        }
        alertTimeLabel.text = act.getString(R.string.map_cfg_alert_time_value, store.alertS)
        alertTime.contentDescription = act.getString(R.string.map_cfg_control_value, act.getString(R.string.map_cfg_alert_time), alertTimeLabel.text)
        val alertVibrate = Switch(act).apply {
            text = act.getString(R.string.map_cfg_alert_vibrate); textSize = 15f; setTextColor(ui.color(R.color.text))
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(16) }
            isChecked = store.alertVibrate
            setOnCheckedChangeListener { _, on -> if (!updating) { store.alertVibrate = on; settingsChanged() } }
        }
        val repeatLaps = Switch(act).apply {
            text = act.getString(R.string.map_cfg_repeat_laps); textSize = 15f; setTextColor(ui.color(R.color.text))
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(16) }
            isChecked = store.repeatLaps
            setOnCheckedChangeListener { _, on -> if (!updating) { store.repeatLaps = on; settingsChanged() } }
        }
        val alertSettings = LinearLayout(act).apply {
            orientation = LinearLayout.VERTICAL
            addView(ui.text(act.getString(R.string.map_cfg_alert_every), 15f).apply { setPadding(0, ui.dp(14), 0, 0) })
            addView(alertEvery)
            addView(sliderSection(R.string.map_cfg_alert_time, alertTimeLabel, alertTime))
            addView(alertVibrate)
            addView(repeatLaps)
            addView(ui.muted(act.getString(R.string.map_cfg_alert_hint)))
        }
        val details = ui.sectionCollapsible(act.getString(R.string.map_cfg_title),
            ui.muted(act.getString(R.string.map_cfg_section_hint)).apply { setPadding(0, ui.dp(14), 0, ui.dp(12)) },
            ui.body(act.getString(R.string.map_cfg_keep)), timeout,
            musicRouteOnly, ui.muted(act.getString(R.string.map_cfg_music_route_only_hint)),
            mode, stepSettings, timeSettings, alertSettings, ui.row(cfgSend, gravity = android.view.Gravity.START), cfgStatus)
        updateControls = {
            updating = true
            timeout.text = timeoutText(store.screenTimeoutS) + "  ▾"
            showSpeed(MapCfg.selectableSpeed(store.offlineSpeedTenths))
            stride.progress = store.offlineStrideCm - MapCfg.MIN_STRIDE
            strideLabel.text = act.getString(R.string.map_cfg_stride_value, store.offlineStrideCm)
            mode.isChecked = store.offlineMode == MapCfg.MODE_STEPS
            musicRouteOnly.isChecked = store.musicRouteOnly
            alertEvery.text = alertText(store.alertPct, store.alertM) + "  ▾"
            alertTime.progress = store.alertS - MapCfg.MIN_ALERT_S
            alertTimeLabel.text = act.getString(R.string.map_cfg_alert_time_value, store.alertS)
            alertVibrate.isChecked = store.alertVibrate
            repeatLaps.isChecked = store.repeatLaps
            updating = false
        }
        details.onExpand = { if (MapJob.phase == MapJob.Phase.IDLE && !SyncRunner.isRunning()) { cfgNote = ""; MapJob.sendConfig(act, readOnly = true) } }
        return ui.sectionCard(details)
    }

    fun render() {
        val busy = MapJob.phase == MapJob.Phase.SENDING
        if (!busy && MapJob.cfgRevision != seenDataRevision) {
            seenDataRevision = MapJob.cfgRevision
            updateControls?.invoke()
            cfgNote = if (store.hasConfigEdits()) act.getString(R.string.map_cfg_unsent) else ""
            val conflict = MapJob.cfgConflict
            if (conflict != 0) {
                seenCfgRevision = MapJob.cfgRevision
                val field = when (conflict) {
                    1 -> "screen timeout"; 2 -> "speed or pace"; 4 -> "movement mode"; 8 -> "stride"; 32 -> "alert share of the route"; 64 -> "alert time"; 128 -> "alert vibration"; 256 -> "lap repeat"; 512 -> "alert distance"; else -> "music behavior"
                }
                android.app.AlertDialog.Builder(act).setTitle("Choose $field")
                    .setMessage("This setting changed on both the band and the phone. Which value should be kept?")
                    .setPositiveButton("Use phone") { _, _ -> preferredFields = preferredFields or conflict; MapJob.sendConfig(act, preferPhone = preferredFields) }
                    .setNegativeButton("Use band") { _, _ -> store.discardConfigEdit(conflict); MapJob.sendConfig(act, preferPhone = preferredFields) }
                    .show()
            }
        }
        when {
            MapJob.cfgSending -> ui.bandResult(cfgSend, cfgStatus, MapJob.cfgMessage, Ui.Outcome.PENDING)
            cfgNote.isNotEmpty() -> ui.bandResult(cfgSend, cfgStatus, cfgNote, Ui.Outcome.PENDING)
            MapJob.cfgMessage.isNotEmpty() -> {
                val done = MapJob.cfgRevision != seenCfgRevision; seenCfgRevision = MapJob.cfgRevision
                ui.bandResult(cfgSend, cfgStatus, MapJob.cfgMessage, if (MapJob.cfgFailed) Ui.Outcome.FAIL else Ui.Outcome.OK, done)
            }
        }
        ui.enable(cfgSend, !busy)
    }
}
