package dev.fit3.home

import android.app.Activity
import android.app.AlertDialog
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.LinearLayout
import android.widget.Spinner

/** Manual cloud setup and guarded scene selection. No scene is run while configuring. */
class HomeSettings(private val activity: Activity, private val ui: Ui, private val close: () -> Unit, private val saved: () -> Unit) {
    fun build(): View {
        val store = SettingsStore(activity)
        val registry = HomeSceneRegistry(activity)
        val existing = store.loadCloud()
        val selected = existing?.scenes?.toMutableMap() ?: mutableMapOf()
        val (scroll, col) = ui.subScreen("Home settings", "Connect Tuya and choose a scene for each button", activity.getString(R.string.tab_home), close)
        col.addView(ui.heading("Tuya cloud"))
        col.addView(ui.body("Enter your Tuya Cloud project credentials and the Home ID of the home containing your scenes. Credentials are encrypted on this phone."))
        val regions = listOf("us", "eu", "cn", "in", "us-e", "eu-w")
        val region = Spinner(activity).apply {
            adapter = ArrayAdapter(activity, android.R.layout.simple_spinner_dropdown_item, listOf("Western America (us)", "Central Europe (eu)", "China (cn)", "India (in)", "Eastern America (us-e)", "Western Europe (eu-w)"))
            setSelection(regions.indexOf(existing?.region).coerceAtLeast(0))
            contentDescription = "Tuya data center"
        }
        col.addView(ui.muted("Data center")); col.addView(region)
        val access = ui.input("Access ID").apply { setText(existing?.accessId ?: "") }
        val secret = ui.input("Access secret").apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
            setText(existing?.accessSecret ?: "")
        }
        val home = ui.input("Home ID").apply { setText(existing?.scenes?.values?.firstOrNull()?.homeId ?: "") }
        col.addView(access); col.addView(secret); col.addView(home)
        val message = ui.status(); col.addView(message)
        fun config(scenes: Map<String, CloudScene> = selected.toMap()) =
            CloudConfig(regions[region.selectedItemPosition], access.text.toString().trim(), secret.text.toString().trim(), scenes)
        fun validHome() = home.text.toString().trim().matches(Regex("[A-Za-z0-9_-]{1,128}"))

        val connection = ui.secondary("Check connection") {
            val draft = config()
            if (runCatching { draft.validate() }.isFailure) {
                ui.setStatus(message, "Check the data center and credentials first.", true); return@secondary
            }
            if (draft.scenes.isEmpty()) {
                ui.setStatus(message, "Assign at least one scene before checking the connection.", true); return@secondary
            }
            ui.setStatus(message, "Checking connection…")
            try {
                Execution.worker.execute {
                    val checks = Backend(Settings(draft)).checkCloud()
                    activity.runOnUiThread {
                        if (activity.isFinishing || activity.isDestroyed) return@runOnUiThread
                        val ok = checks.isNotEmpty() && checks.all { it.ok }
                        ui.setStatus(message, if (ok) "Connected. All assigned scenes are available." else
                            checks.filter { !it.ok }.joinToString("\n") { "${it.key}: ${it.detail}" }.ifEmpty { "Could not check the connection." }, !ok)
                    }
                }
            } catch (_: java.util.concurrent.RejectedExecutionException) { ui.setStatus(message, activity.getString(R.string.busy), true) }
        }
        col.addView(connection)
        col.addView(ui.heading("Button scenes").apply { setPadding(0, ui.dp(20), 0, ui.dp(6)) })
        col.addView(ui.body("Tap a room and enter the exact name of its Tuya tap-to-run scene. Use + to add another scene for that room. Adding or deleting scenes takes effect immediately. Use toggle scenes for individual switches, or choose your own custom scenes. Custom scenes may not support All lights off."))
        val mapping = ui.column(); col.addView(mapping)
        fun canChangeScenes(): Boolean {
            if (!BandUiJobs.running) return true
            ui.setStatus(message, "Wait for the band operation to finish before changing scenes.", true)
            return false
        }
        fun refreshMappings() {
            mapping.removeAllViews()
            registry.entries().forEach { entry ->
                val icon = entry.icon
                val title = HomeLayoutModel.iconNames[icon] + if (entry.number > 1) " ${entry.number}" else ""
                val value = if (entry.command == 0) "Not assigned" else selected[Settings.key(entry.command)]?.name ?: "Not assigned"
                val row = LinearLayout(activity).apply {
                    orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
                    setBackgroundResource(R.drawable.bg_row); setPadding(ui.dp(12), ui.dp(10), ui.dp(12), ui.dp(10))
                    val action = ui.secondary(if (entry.number == 1) "+" else "−") {
                        if (!canChangeScenes()) return@secondary
                        if (entry.number == 1) {
                            val added = runCatching { registry.add(icon) }.getOrNull()
                            if (added == null) ui.setStatus(message, "No scene slots available. Delete a duplicate first.", true)
                            else { refreshMappings(); ui.setStatus(message, "Added ${HomeLayoutModel.iconNames[icon]} ${added.number}.") }
                        } else {
                            AlertDialog.Builder(activity).setTitle("Delete $title?")
                                .setMessage("This removes its scene assignment and any matching band button. Save the updated buttons to the band from the Home screen.")
                                .setNegativeButton(activity.getString(R.string.cancel), null)
                                .setPositiveButton("Delete") { _, _ ->
                                    if (!canChangeScenes()) return@setPositiveButton
                                    val removed = runCatching { registry.remove(entry.command) }.getOrDefault(false)
                                    if (!removed) ui.setStatus(message, "Could not delete $title. Try again.", true)
                                    else {
                                        selected.remove(Settings.key(entry.command)); refreshMappings()
                                        ui.setStatus(message, "$title deleted. Save band buttons to apply the change to the band.")
                                    }
                                }.show()
                        }
                    }.apply { contentDescription = if (entry.number == 1) "Add ${HomeLayoutModel.iconNames[icon]} scene" else "Delete $title scene" }
                    addView(action, LinearLayout.LayoutParams(ui.dp(48), ui.dp(48)).apply { marginEnd = ui.dp(8) })
                    addView(HomeLayoutCard.sceneIcon(activity, ui, icon, if (entry.number > 1) entry.number else 0), LinearLayout.LayoutParams(ui.dp(42), ui.dp(42)))
                    addView(ui.column().apply {
                        addView(ui.text(title, 16f, bold = true))
                        addView(ui.body(value))
                    }, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = ui.dp(14) })
                    addView(ui.text("›", 22f))
                    contentDescription = "$title, scene $value"; isClickable = true; isFocusable = true
                }
                row.setOnClickListener {
                    if (entry.command == 0 && !canChangeScenes()) return@setOnClickListener
                    val assigned = if (entry.command == 0) registry.ensureCommand(icon) else entry
                    if (assigned == null || assigned.command == 0) {
                        ui.setStatus(message, "No scene slots available. Delete a duplicate first.", true)
                        return@setOnClickListener
                    }
                    val key = Settings.key(assigned.command)
                    val field = ui.input("Exact Tuya scene name").apply { setText(selected[key]?.name ?: ""); setSingleLine(true) }
                    val body = ui.column().apply {
                        setPadding(ui.dp(22), ui.dp(4), ui.dp(22), 0)
                        addView(ui.body("Enter the scene name exactly as it appears in Tuya. Leave empty to remove the assignment. If the scene changed in Tuya, tap Refresh."))
                        addView(field)
                    }
                    val dialog = AlertDialog.Builder(activity).setTitle(title).setView(body)
                        .setNegativeButton(activity.getString(R.string.cancel), null)
                        .setNeutralButton("Refresh", null)
                        .setPositiveButton(activity.getString(R.string.save), null).create()
                    dialog.setOnShowListener {
                        val save = dialog.getButton(AlertDialog.BUTTON_POSITIVE)
                        fun resolve(refresh: Boolean) {
                            val name = field.text.toString().trim()
                            if (name.isEmpty()) { selected.remove(key); refreshMappings(); dialog.dismiss(); return }
                            if (!refresh && name == selected[key]?.name) { dialog.dismiss(); return }
                            val draft = config(emptyMap())
                            if (runCatching { draft.validate() }.isFailure || !validHome()) {
                                field.error = "Enter valid Tuya credentials and Home ID first."
                                return
                            }
                            val homeId = home.text.toString().trim()
                            save.isEnabled = false
                            dialog.getButton(AlertDialog.BUTTON_NEUTRAL).isEnabled = false
                            field.error = null
                            ui.setStatus(message, "Checking scene name with Tuya…")
                            try {
                                Execution.worker.execute {
                                    val result = runCatching { TuyaCloud(draft, HttpsTuyaExchange(draft.host, 10000), TokenCache()).discover(homeId) }
                                    activity.runOnUiThread {
                                        if (activity.isFinishing || activity.isDestroyed || !dialog.isShowing) return@runOnUiThread
                                        save.isEnabled = true
                                        dialog.getButton(AlertDialog.BUTTON_NEUTRAL).isEnabled = true
                                        result.onSuccess { scenes ->
                                            val matches = scenes.filter { it.name == name }
                                            when (matches.size) {
                                                0 -> { field.error = "No enabled scene has this exact name."; ui.setStatus(message, "Scene not found. Check its name in Tuya.", true) }
                                                1 -> { selected[key] = matches.single(); refreshMappings(); dialog.dismiss(); ui.setStatus(message, "Scene found. Save Home settings to apply it.") }
                                                else -> {
                                                    dialog.dismiss()
                                                    AlertDialog.Builder(activity).setTitle("Choose $name")
                                                        .setItems(matches.map { "${it.name} (${it.sceneId})" }.toTypedArray()) { _, i ->
                                                            selected[key] = matches[i]; refreshMappings(); ui.setStatus(message, "Scene found. Save Home settings to apply it.")
                                                        }.setNegativeButton(activity.getString(R.string.cancel), null).show()
                                                }
                                            }
                                        }.onFailure { field.error = "Could not load scenes."; ui.setStatus(message, "Could not check Tuya. Check your credentials, Home ID and cloud permissions.", true) }
                                    }
                                }
                            } catch (_: java.util.concurrent.RejectedExecutionException) {
                                save.isEnabled = true; dialog.getButton(AlertDialog.BUTTON_NEUTRAL).isEnabled = true
                                ui.setStatus(message, activity.getString(R.string.busy), true)
                            }
                        }
                        save.setOnClickListener { resolve(false) }
                        dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener { resolve(true) }
                    }
                    dialog.show()
                }
                mapping.addView(row, LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(6) })
            }
        }
        refreshMappings()
        col.addView(ui.row(ui.secondary(activity.getString(R.string.cancel), close), ui.primary(activity.getString(R.string.save)) {
            runCatching { store.saveCloud(config()) }.onSuccess { saved() }
                .onFailure { ui.setStatus(message, "Check the data center and credentials before saving.", true) }
        }))
        return scroll
    }
}
