package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.provider.OpenableColumns
import android.text.InputType
import android.view.View
import android.widget.*
import dev.fit3.home.map.*
import java.util.Locale

/**
 * The Map tab: one card for the route and its band map (map, import, corridor, download, send), then Live position. [MainActivity] forwards the file-picker result, shared links and start/stop. Test tools live in [SettingsScreen].
 */
class MapTab(private val act: Activity, private val ui: Ui) {
    companion object { const val PICK = 41; const val LOG = "fit3-maps"; const val ROUTE = 0xFFA7C8FF.toInt(); const val BACKDROP = 0xFF292E2B.toInt() }
    private val store = MapStore(act)
    private val mapSettings = MapSettingsCard(act, ui)
    private val library = MapLibrary(act)
    private lateinit var libraryInfo: TextView
    private lateinit var libraryButton: Button
    private lateinit var saveButton: Button
    private var route: List<LatLon>? = null
    private var corridorM = store.widthM
    private lateinit var routeTitle: TextView
    private lateinit var routeInfo: TextView
    private lateinit var routeStatus: TextView
    private lateinit var linkField: EditText
    private lateinit var gpxImport: Ui.Collapsible
    private lateinit var linkImport: Ui.Collapsible
    private lateinit var areaSelection: Ui.Collapsible
    private lateinit var routeOptions: View
    private lateinit var area: Ui.Collapsible
    private lateinit var importButton: Button
    private lateinit var widthLabel: TextView
    private lateinit var widthSeek: SeekBar
    private lateinit var status: TextView
    private lateinit var download: Button
    private lateinit var routeOnly: Button
    private lateinit var selectAreaButton: Button
    private lateinit var layersButton: Button
    private lateinit var createStatus: TextView
    private lateinit var cancelDownload: Button
    private lateinit var warn: TextView
    private lateinit var chip: TextView
    private lateinit var canvas: RouteCanvas
    private lateinit var mapColors: IntArray
    private var expandDialog: android.app.Dialog? = null
    private var decodedMap: DecodedMap? = null
    private var mapStamp: Pair<Long, Long>? = null
    private var shownRoute: List<LatLon>? = null
    private lateinit var preview: MapPreviewView
    private val pinStore = MapPins(act)
    private var expandedPreview: MapPreviewView? = null
    private lateinit var send: Button
    private lateinit var sendStatus: TextView
    private lateinit var feedText: TextView
    private lateinit var feedDetail: TextView
    private lateinit var feedButton: Button
    private var feedNote = ""
    private lateinit var permCard: View
    private lateinit var permText: TextView
    private var permStage = 0   // 0 not started, 1 foreground batch asked, 2 background location asked, 3 battery asked: one chain per tap
    /** A pre-check message for Send to band (allow Nearby devices, busy): not a band result, so no glow. */
    private var sendNote = ""; private var sendNoteError = false
    private var seenSendRevision = MapJob.sendRevision
    private var routeError: String? = null
    private var importRevision = RouteImportJob.state.revision
    private lateinit var pickButton: Button
    private val listener: () -> Unit = { act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) render() } }

    /** Each time the Map tab is shown: the pending-migration dot and banner ([BandMigration.attach]). */
    var onShown: () -> Unit = {}
        private set

    fun build(): View {
        val (scroll, col) = ui.screen(act.getString(R.string.map_title), act.getString(R.string.map_subtitle))
        onShown = BandMigration.attach(act, ui, col, BandMigration.MAP.app)
        runCatching { library.migrate() }.onFailure { routeError = "Could not migrate your existing map: ${it.message}" }
        libraryInfo = ui.body("")
        libraryButton = ui.secondary("Open library") { openLibrary() }
        col.addView(DesyncChip(act, ui, setOf(BandSection.MAPS)).view)
        col.addView(ui.card(ui.titleRow(ui.heading("My maps"), libraryInfo, libraryButton)))
        // Create controls stay separate from the current map and live position.
        routeTitle = ui.heading(""); routeInfo = ui.body("")
        routeStatus = ui.status()
        chip = ui.chip("")
        canvas = RouteCanvas(act).apply { layoutParams = FrameLayout.LayoutParams(-1, -1) }
        val grey = ui.color(R.color.text_secondary)
        mapColors = intArrayOf(withAlpha(grey, 150), withAlpha(grey, 120), withAlpha(grey, 90), withAlpha(grey, 70))
        preview = MapPreviewView(act, mapColors, ROUTE, BACKDROP).apply { layoutParams = FrameLayout.LayoutParams(-1, -1) }
        setupPins(preview)
        val viewport = FrameLayout(act).apply {
            layoutParams = LinearLayout.LayoutParams(-1, ui.dp(240)).apply { topMargin = ui.dp(12); bottomMargin = ui.dp(4) }
            outlineProvider = android.view.ViewOutlineProvider.BACKGROUND; background = ui.rounded(BACKDROP, 17); clipToOutline = true
            addView(canvas); addView(preview)
            addView(overlayButtons(true, canvas, preview))
        }
        linkField = ui.input(act.getString(R.string.map_link_hint), uri = true)
        importButton = ui.secondary(act.getString(R.string.map_link_import)) { startImport(linkField.text.toString()) }
        pickButton = ui.secondary(act.getString(R.string.map_pick)) { pick() }
        widthLabel = ui.muted("")
        widthSeek = SeekBar(act).apply {
            max = (1000 - 100) / 50; progress = (corridorM.coerceIn(100, 1000) - 100) / 50
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(s: SeekBar?, p: Int, fromUser: Boolean) { corridorM = 100 + p * 50; if (fromUser) { store.widthM = corridorM; store.builtWidthM = 0; render() } else renderWidth() }
                override fun onStartTrackingTouch(s: SeekBar?) {}
                override fun onStopTrackingTouch(s: SeekBar?) { render() }
            })
        }
        status = ui.status()
        download = ui.secondary("Download route map") { startDownload() }
        routeOnly = ui.secondary("Prepare route only") { startRouteOnly() }
        warn = ui.status()
        sendStatus = ui.status()
        send = ui.primary(act.getString(R.string.map_send)) { startSend() }
        area = ui.collapsible("", widthLabel, widthSeek)
        selectAreaButton = ui.secondary("Choose an area") { selectArea() }
        gpxImport = ui.collapsible("Import a GPX file", ui.muted("Choose a GPX track or route saved on your phone."), pickButton)
        linkImport = ui.collapsible("Use a Google Maps link", ui.muted("In Google Maps, create directions with a start and destination. Share them to this app, or paste the link here."), linkField, importButton)
        areaSelection = ui.collapsible("Select an area", ui.muted("Choose an area on the map to download. This creates a map without a route."), selectAreaButton)
        routeOptions = ui.column().apply {
            addView(ui.heading("Prepare the imported route"))
            addView(ui.muted("Choose the map width, then download the surrounding map. Or prepare just the route without map data."))
            addView(area.view); addView(download); addView(routeOnly)
        }
        createStatus = ui.status()
        cancelDownload = ui.secondary("Cancel download") { MapJob.cancelDownload() }
        col.addView(ui.card(ui.heading("Create a map"), ui.muted("Choose how to start. Then review your map, choose layers, and send it to your band below."),
            gpxImport.view, linkImport.view, areaSelection.view, routeStatus, routeOptions, createStatus, cancelDownload))
        saveButton = ui.secondary("Save to library") { saveMap() }
        layersButton = ui.secondary("Choose layers & preview") {
            if (store.hasLayerSource()) MapLayerEditor.show(act, ui, store) { render() }
            else AppDialog.Builder(act).setMessage("Download the map again to choose from all available layers. Saved maps contain only the layers selected when they were saved.").setPositiveButton("OK", null).show()
        }.apply { (layoutParams as LinearLayout.LayoutParams).gravity = android.view.Gravity.CENTER_HORIZONTAL }
        val managePinsButton = ui.secondary("Manage reference pins") { managePins() }.apply {
            (layoutParams as LinearLayout.LayoutParams).gravity = android.view.Gravity.CENTER_HORIZONTAL
        }
        col.addView(ui.card(ui.titleRow(routeTitle, routeInfo, chip), viewport, layersButton, ui.muted("Long-press the map to add a reference pin."), managePinsButton, ui.row(saveButton, send), status, warn, sendStatus,
            ui.text(act.getString(R.string.map_source), 11f, ui.color(R.color.text_secondary)).apply { setPadding(0, ui.dp(8), 0, 0) }))
        // 3. Live position: one line and one Start/Stop button.
        feedText = ui.body("")
        feedDetail = ui.status()
        feedButton = ui.secondary(act.getString(R.string.pos_feed_start)) { if (PosFeedJob.running) PosFeedJob.requestStop(act) else startFeed(false) }.apply { (layoutParams as LinearLayout.LayoutParams).topMargin = 0 }
        col.addView(ui.card(ui.titleRow(ui.heading(act.getString(R.string.pos_feed_title)), feedText, feedButton), feedDetail))
        permText = ui.body("")
        permCard = ui.card(ui.heading(act.getString(R.string.perm_title)), permText, ui.secondary(act.getString(R.string.perm_request_all)) { requestAllPermissions() })
        col.addView(permCard)
        col.addView(routingSettings())
        col.addView(mapSettings.build())
        route = if (store.routeFile.exists()) store.route() else null
        render()
        return scroll
    }


    private fun routingSettings(): View {
        val settings = RouteSettings(act)
        val provider = ui.selector("Routing service", listOf("Google Routes", "OpenStreetMap"),
            { if (settings.provider == RoutingProvider.GOOGLE) 0 else 1 }) {
            settings.provider = if (it == 0) RoutingProvider.GOOGLE else RoutingProvider.OPENSTREETMAP
        }
        val key = ui.input("Google Routes API key").apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
        }
        val status = ui.status()
        val save = ui.secondary("Save Google key") {
            try {
                settings.saveKey(key.text.toString())
                key.text.clear()
                ui.setStatus(status, "Google Routes key saved.", false)
            } catch (e: Exception) { ui.setStatus(status, "Could not save the key: ${e.message}", true) }
        }
        return ui.sectionCard(ui.sectionCollapsible("Route import settings",
            ui.muted("Choose the service used to route imported Google Maps links. OpenStreetMap routes can differ from Google Maps."),
            provider, ui.muted("For Google Routes, enable the Routes API in Google Cloud and paste your key here. Leave blank and save to clear it."),
            key, save, status))
    }

    /** Small round dark buttons on a map: Expand (inline only), Fit and a compass that realigns north. */
    private fun overlayButtons(expand: Boolean, vararg views: ZoomView): LinearLayout = LinearLayout(act).apply {
        orientation = LinearLayout.VERTICAL
        layoutParams = FrameLayout.LayoutParams(-2, -2, android.view.Gravity.TOP or android.view.Gravity.END).apply { topMargin = ui.dp(8); rightMargin = ui.dp(8) }
        fun btn(icon: Int, label: String, onClick: () -> Unit) = ImageButton(act).apply {
            setImageResource(icon); background = ui.rounded(0xAA000000.toInt(), 18); contentDescription = label
            setOnClickListener { onClick() }
        }
        fun add(b: View) = addView(b, LinearLayout.LayoutParams(ui.dp(36), ui.dp(36)).apply { if (childCount > 0) topMargin = ui.dp(6) })
        if (expand) add(btn(R.drawable.ic_expand, act.getString(R.string.map_expand)) { expandMap() })
        add(btn(R.drawable.ic_fit, act.getString(R.string.map_fit_desc)) { views.forEach { it.zoom.reset() } })
        val compass = btn(R.drawable.ic_compass, act.getString(R.string.map_north_desc)) { views.forEach { it.zoom.alignNorth() } }
        add(compass)
        views.forEach { v -> v.zoom.onChange = { compass.rotation = v.zoom.rotation } }
    }

    /** The enlarged map popup: the app's standard dialog (card on the dimmed scrim, above everything), the same content as the inline view with its own zoom. */
    private fun expandMap() {
        val map = decodedMap
        val big: View = if (map != null) MapPreviewView(act, mapColors, ROUTE, BACKDROP).apply { setMap(map); setupPins(this); expandedPreview = this } else RouteCanvas(act).apply { route = this@MapTab.route }
        val frame = FrameLayout(act).apply {
            outlineProvider = android.view.ViewOutlineProvider.BACKGROUND; background = ui.rounded(BACKDROP, 17); clipToOutline = true
            addView(big, FrameLayout.LayoutParams(-1, (act.resources.displayMetrics.heightPixels * 0.6f).toInt())); addView(overlayButtons(false, big as ZoomView))
        }
        val d = AppDialog.Builder(act).setTitle(act.getString(R.string.map_popup_title)).setView(frame).setLarge(true)
            .setNegativeButton("Close", null)
            .setOnDismissListener { expandedPreview = null; expandDialog = null }.create()
        expandDialog?.dismiss(); expandDialog = d; d.show()
    }

    private fun refreshPins() {
        val map = decodedMap ?: return
        val pins = pinStore.get(map)
        preview.pins = pins; expandedPreview?.pins = pins
    }

    private fun savePins(map: DecodedMap, pins: List<MapPin>) {
        pinStore.put(map, pins)
        runCatching { library.updatePins(pins) }.onFailure { routeError = "Could not save pins: ${it.message}" }
        refreshPins()
    }

    private fun setupPins(view: MapPreviewView) {
        view.onPinPress = { x, y ->
            val map = decodedMap
            if (map != null) {
                if (pinStore.get(map).size >= MapPins.MAX) {
                    AppDialog.Builder(act).setMessage("You can add up to ${MapPins.MAX} pins. Remove one first.").setPositiveButton("OK", null).show()
                } else {
                    val input = ui.input("Pin label (up to 20 characters)").apply {
                        filters = arrayOf(android.text.InputFilter.LengthFilter(MapPins.LABEL))
                        isSingleLine = true
                    }
                    val dialog = AppDialog.Builder(act).setTitle("Add reference pin").setView(input)
                        .setNegativeButton("Cancel", null).setPositiveButton("Add", null).create()
                    dialog.setOnShowListener {
                        dialog.getButton(AppDialog.BUTTON_POSITIVE).setOnClickListener {
                            val label = input.text.toString().trim()
                            if (label.isEmpty() || label.any { it !in ' '..'~' }) {
                                input.error = "Use 1–20 basic Latin characters"
                            } else {
                                savePins(map, pinStore.get(map) + MapPin(x, y, label)); dialog.dismiss()
                            }
                        }
                    }
                    dialog.show()
                }
            }
        }
    }

    private fun managePins() {
        val map = decodedMap
        if (map == null) { AppDialog.Builder(act).setMessage("Download a band map first, then long-press it to add pins.").setPositiveButton("OK", null).show(); return }
        val pins = pinStore.get(map)
        if (pins.isEmpty()) { AppDialog.Builder(act).setMessage("Long-press the map to add a reference pin.").setPositiveButton("OK", null).show(); return }
        AppDialog.Builder(act).setTitle("Remove a reference pin")
            .setItems(pins.map { it.label }.toTypedArray()) { _, index ->
                AppDialog.Builder(act).setMessage("Remove ${pins[index].label}?")
                    .setNegativeButton("Cancel", null).setPositiveButton("Remove") { _, _ ->
                        savePins(map, pins.filterIndexed { i, _ -> i != index })
                    }.show()
            }.setNegativeButton("Done", null).show()
    }

    private fun withAlpha(c: Int, a: Int) = (c and 0x00FFFFFF) or (a shl 24)
    fun start() { MapJob.listeners.add(listener); PosFeedJob.listeners.add(listener); BandLink.listeners.add(listener); RouteImportJob.listeners.add(listener); render() }
    fun stop() { expandDialog?.dismiss(); MapJob.listeners.remove(listener); PosFeedJob.listeners.remove(listener); BandLink.listeners.remove(listener); RouteImportJob.listeners.remove(listener) }

    /** [replay] = true walks the route at 1.4 m/s instead of reading the GPS (started from Settings > Debug). */
    fun startFeed(replay: Boolean) {
        if (replay && store.route() == null) { feedNote = act.getString(R.string.pos_feed_need_route); render(); return }
        val missing = ArrayList<String>()
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) missing += Manifest.permission.BLUETOOTH_CONNECT
        if (android.os.Build.VERSION.SDK_INT >= 33 && act.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) missing += Manifest.permission.POST_NOTIFICATIONS
        if (!replay && !hasLocationPermission(act)) {
            missing += Manifest.permission.ACCESS_COARSE_LOCATION
            missing += Manifest.permission.ACCESS_FINE_LOCATION
        }
        // Started from the screen the feed works without "all the time" location; the checklist below still asks for it (band-started feeds need it).
        if (missing.isNotEmpty()) {
            act.requestPermissions(missing.toTypedArray(), 3)
            feedNote = act.getString(if (Manifest.permission.ACCESS_FINE_LOCATION in missing) R.string.pos_feed_allow_location else R.string.map_allow_nearby); render(); return
        }
        if (SyncRunner.isRunning() || MapJob.phase == MapJob.Phase.SENDING || PosProbeJob.running || BandLink.busy) { feedNote = BandLink.busyText(act.getString(R.string.pos_feed_busy)); render(); return }
        feedNote = ""
        try { PosFeedService.start(act, replay) } catch (e: Exception) { feedNote = "${e.javaClass.simpleName}: ${e.message}" }
        render()
    }

    private fun needName(n: AppPermissions.Need) = act.getString(when (n) {
        AppPermissions.Need.LOCATION -> R.string.perm_location
        AppPermissions.Need.BACKGROUND -> R.string.perm_background
        AppPermissions.Need.NEARBY -> R.string.perm_nearby
        AppPermissions.Need.NOTIFICATIONS -> R.string.perm_notifications
        AppPermissions.Need.RESTRICTED -> R.string.perm_restricted
        AppPermissions.Need.PHOTOS -> R.string.perm_title_photos
        AppPermissions.Need.NOTIFICATION_ACCESS -> R.string.perm_title_notification_access
        AppPermissions.Need.CALLS -> R.string.perm_title_calls
        AppPermissions.Need.BATTERY -> R.string.perm_battery
    })

    /** Re-checks the permission checklist (on entering the page and after every system answer); the card shows only while something is missing. */
    private fun renderPermissions() {
        val missing = AppPermissions.missingForGps(act)
        permCard.visibility = if (missing.isEmpty()) View.GONE else View.VISIBLE
        permText.text = act.getString(R.string.perm_missing, missing.joinToString(", ") { needName(it) })
    }

    /** One tap walks the checklist: foreground permissions together, then "all the time" location (Android asks separately), then the battery exemption. */
    fun requestAllPermissions() { permStage = 0; stepPermissions() }

    private fun stepPermissions() {
        val missing = AppPermissions.missingForGps(act)
        val requestable = AppPermissions.notificationsRequestable(act)
        val request = AppPermissions.nextRequest(missing, requestable)
        val stage = if (request.isEmpty()) 3 else if (AppPermissions.Need.LOCATION in missing || request.size > 1 || request[0] != Manifest.permission.ACCESS_BACKGROUND_LOCATION) 1 else 2
        if (stage <= permStage) { renderPermissions(); return }   // this step was already asked in this chain (denied or ignored): do not loop
        permStage = stage
        when {
            request.isNotEmpty() -> act.requestPermissions(request, 3)
            // Both are fixed on the app's settings page: notifications switched off there, and the "Restricted" battery setting.
            AppPermissions.Need.RESTRICTED in missing || (AppPermissions.Need.NOTIFICATIONS in missing && !requestable) -> AppPermissions.openAppSettings(act)
            AppPermissions.Need.BATTERY in missing -> AppPermissions.requestBatteryExemption(act)
            else -> renderPermissions()
        }
    }

    /** The system's answer to a permission request: show what is still missing and, inside one "allow all" chain, ask for the next step. */
    fun onPermissionsResult() { renderPermissions(); if (permStage in 1..2) stepPermissions() }

    /** The one-line live position state shown beside Start/Stop. */
    private fun feedLine(): String {
        val st = PosFeedJob.status
        if (!PosFeedJob.running) return act.getString(R.string.pos_feed_idle)
        if (PosFeedJob.replay) return act.getString(R.string.pos_feed_replaying)
        return when (st?.state) {
            null, PosFeed.State.CONNECTING -> act.getString(R.string.pos_feed_connecting)
            PosFeed.State.WAITING_FIX -> act.getString(R.string.pos_feed_waiting, "…")
            PosFeed.State.SENDING -> st.accuracyM?.let { act.getString(R.string.pos_feed_sharing, it.toInt()) } ?: act.getString(R.string.pos_feed_sharing_nofix)
            PosFeed.State.RECONNECTING -> act.getString(R.string.pos_feed_reconnecting, st.retryInS)
            PosFeed.State.STOPPED -> act.getString(R.string.pos_feed_stopped)
        }
    }

    /** Problems only: a rejected fix, off route, a notice or an error. */
    private fun feedProblems(): String {
        val st = PosFeedJob.status
        val lines = ArrayList<String>()
        if (!PosFeedJob.running) { PosFeedJob.notice.ifEmpty { feedNote }.takeIf { it.isNotEmpty() }?.let { lines += it; if (PosFeedJob.notice.isNotEmpty()) GpsDiagnostics.summary().takeIf { d -> d.isNotEmpty() }?.let { d -> lines += d } }; st?.error?.let { lines += act.getString(R.string.pos_feed_error, it) }; return lines.joinToString("\n") }
        if (st?.state == PosFeed.State.SENDING && st.percent == null) lines += act.getString(R.string.pos_feed_progress_unknown)
        st?.offRouteM?.takeIf { it > 100 }?.let { lines += act.getString(R.string.pos_feed_off_route, it.toInt()) }
        if (PosFeedJob.notice.isNotEmpty()) { lines += PosFeedJob.notice; GpsDiagnostics.summary().takeIf { it.isNotEmpty() }?.let { lines += it } }
        st?.error?.let { lines += act.getString(R.string.pos_feed_error, it) }
        return lines.joinToString("\n")
    }

    // ---- Route: GPX file ----
    private fun pick() {
        val i = Intent(Intent.ACTION_OPEN_DOCUMENT).apply { addCategory(Intent.CATEGORY_OPENABLE); type = "*/*" }
        try { act.startActivityForResult(i, PICK) } catch (_: android.content.ActivityNotFoundException) { routeError = act.getString(R.string.map_pick_unavailable); render() }
    }

    /** The file picker's answer. */
    fun onPicked(uri: Uri) {
        if (MapJob.phase != MapJob.Phase.IDLE) return
        routeError = null; RouteImportJob.file(act, uri); render()
    }

    // ---- Route: Google Maps link ----
    /** A link shared to this app from Google Maps: fill it in and import it. */
    fun importShared(text: String) { linkField.setText(text); linkImport.expand(); startImport(text) }

    fun saveState(out: android.os.Bundle) {
        out.putString("mapLinkDraft", linkField.text.toString())
        out.putBoolean("mapGpxExpanded", gpxImport.expanded)
        out.putBoolean("mapLinkExpanded", linkImport.expanded)
        out.putBoolean("mapAreaSelectionExpanded", areaSelection.expanded)
        out.putBoolean("mapAreaExpanded", area.expanded)
        out.putString("mapRouteError", routeError)
    }

    fun restoreState(state: android.os.Bundle?) {
        if (state == null) return
        linkField.setText(state.getString("mapLinkDraft", ""))
        gpxImport.expand(state.getBoolean("mapGpxExpanded"))
        linkImport.expand(state.getBoolean("mapLinkExpanded"))
        areaSelection.expand(state.getBoolean("mapAreaSelectionExpanded"))
        area.expand(state.getBoolean("mapAreaExpanded"))
        routeError = state.getString("mapRouteError")
        render()
    }

    private fun startImport(text: String) {
        if (MapJob.phase != MapJob.Phase.IDLE) return
        routeError = null; RouteImportJob.link(act, text); render()
    }

    // ---- Band map ----
    private fun startDownload() {
        if (RouteImportJob.state.running) return
        val r = route
        if (r == null) { routeError = act.getString(R.string.map_need_route); render(); return }
        routeError = null; store.widthM = corridorM
        MapJob.download(act, store, r, corridorM)
        render()
    }

    private fun startRouteOnly() {
        if (RouteImportJob.state.running) return
        val r = route ?: return
        routeError = null
        MapJob.routeOnly(act, store, r, corridorM)
        render()
    }

    private fun isRouteOnly(map: DecodedMap) = map.route.isNotEmpty() && map.roads.isEmpty() && map.waterways.isEmpty() && map.waterAreas.isEmpty()

    private fun selectArea() {
        if (MapJob.phase != MapJob.Phase.IDLE || RouteImportJob.state.running || PosFeedJob.running) return
        MapAreaSelector.show(act, route?.firstOrNull()) { bounds -> MapJob.downloadArea(act, store, bounds); render() }
    }

    private fun libraryError(t: Throwable) {
        AppDialog.Builder(act).setMessage(t.message ?: "Could not update the map library.").setPositiveButton("OK", null).show()
    }

    private fun askName(title: String, initial: String, done: (String) -> Unit) {
        val input = ui.input("Map name (up to 20 characters)").apply {
            isSingleLine = true; filters = arrayOf(android.text.InputFilter.LengthFilter(20)); setText(initial)
        }
        val d = AppDialog.Builder(act).setTitle(title).setView(input).setNegativeButton("Cancel", null).setPositiveButton("Save", null).create()
        d.setOnShowListener { d.getButton(AppDialog.BUTTON_POSITIVE).setOnClickListener {
            try { done(MapLibrary.validName(input.text.toString())); d.dismiss() } catch (e: Exception) { input.error = e.message }
        } }
        d.show()
    }

    private fun saveMap() {
        if (!store.mapFile.exists()) return
        askName("Save map", store.routeName.ifBlank { "Area map" }.take(20)) { name -> library.saveCurrent(name); render() }
    }

    private fun openLibrary() {
        if (MapJob.phase != MapJob.Phase.IDLE || RouteImportJob.state.running) return
        MapLibraryScreen.show(act, ui, library) { item ->
            AppDialog.Builder(act).setTitle(item.name).setItems(arrayOf("Open", "Rename", "Delete")) { _, action ->
                when (action) {
                    0 -> AppDialog.Builder(act).setMessage("Open this map? Save any changes to the current map first.").setNegativeButton("Cancel", null).setPositiveButton("Open") { _, _ ->
                        try {
                            library.open(item.id); route = store.route(); corridorM = store.widthM
                            widthSeek.progress = (corridorM.coerceIn(100, 1000) - 100) / 50
                            mapStamp = null; shownRoute = null; render()
                        } catch (e: Exception) { libraryError(e) }
                    }.show()
                    1 -> askName("Rename map", item.name) { name -> library.rename(item.id, name); render() }
                    2 -> AppDialog.Builder(act).setMessage("Delete ${item.name} from the companion library?").setNegativeButton("Cancel", null).setPositiveButton("Delete") { _, _ ->
                        try { library.delete(item.id); render() } catch (e: Exception) { libraryError(e) }
                    }.show()
                }
            }.setNegativeButton("Cancel", null).show()
        }
    }

    private fun startSend() {
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2)
            sendNote = act.getString(R.string.map_allow_nearby); sendNoteError = false; render(); return
        }
        if (SyncRunner.isRunning() || PosFeedJob.running) { sendNote = BandLink.busyText(act.getString(R.string.map_send_busy)); sendNoteError = true; render(); return }
        val file = store.mapFile
        if (!file.exists() || store.overBudget || (!store.areaMap && decodedMap?.let { !isRouteOnly(it) } != false && store.builtWidthM != corridorM) || RouteImportJob.state.running) return
        val bytes = file.readBytes()
        val selected = library.selected()?.takeIf { library.selectedMatches(bytes) }
        if (selected == null) {
            askName("Name and save this map", store.routeName.ifBlank { "Area map" }.take(20)) { name ->
                library.saveCurrent(name); chooseBandSlot(bytes, name)
            }
        } else chooseBandSlot(bytes, selected.name)
    }

    private fun chooseBandSlot(bytes: ByteArray, name: String) {
        // Slot names are fetched from the band; an unavailable connection must not masquerade as empty slots.
        sendNote = "Checking band slots…"; sendNoteError = false; render()
        MapJob.refreshSlotNames(act) { names, error, recoverable -> act.runOnUiThread {
            if (act.isFinishing || act.isDestroyed) return@runOnUiThread
            if (error != null && recoverable) { sendNote = ""; render(); askIndexRecovery(error, bytes, name); return@runOnUiThread }
            if (error != null) { sendNote = error; sendNoteError = true; render(); return@runOnUiThread }
            val labels = names.mapIndexed { i, n -> "Slot ${i + 1} · ${n ?: "Empty"}" }.toTypedArray()
            AppDialog.Builder(act).setTitle("Send $name to band").setItems(labels) { _, slot ->
                val old = names[slot]
                val run = { sendNote = ""; MapJob.send(act, bytes, slot, name); render() }
                if (old == null) run() else AppDialog.Builder(act).setMessage("Replace $old in slot ${slot + 1}?").setNegativeButton("Cancel", null).setPositiveButton("Replace") { _, _ -> run() }.show()
            }.setNegativeButton("Cancel", null).show()
            sendNote = ""; render()
        } }
    }

    /** The band's map index could not be trusted: offer a retry, or a rebuild of the index from the band's own slot files. */
    private fun askIndexRecovery(error: String, bytes: ByteArray, name: String) {
        AppDialog.Builder(act).setTitle("Band map index unreadable")
            .setMessage("$error\n\nThe connection may simply have dropped: try again first. If it keeps failing, recreate the index: the band's four slots are scanned and every valid map is kept as \"Map 1\" to \"Map 4\" (original names are lost); anything unreadable becomes empty. No map files are deleted.")
            .setNegativeButton("Cancel", null)
            .setNeutralButton("Try again") { _, _ -> chooseBandSlot(bytes, name) }
            .setPositiveButton("Recreate index") { _, _ ->
                sendNote = "Recreating band map index…"; sendNoteError = false; render()
                MapJob.recreateIndex(act) { _, err -> act.runOnUiThread {
                    if (act.isFinishing || act.isDestroyed) return@runOnUiThread
                    if (err != null) { sendNote = err; sendNoteError = true; render() } else chooseBandSlot(bytes, name)
                } }
            }.show()
    }

    private fun renderWidth() { widthLabel.text = act.getString(R.string.map_width_label) + " · " + act.getString(R.string.map_width_value, corridorM); area.title(act.getString(R.string.map_area, corridorM)) }

    private fun render() {
        mapSettings.render()
        renderWidth()
        val fr = PosFeedJob.running
        val count = library.entries().size
        libraryInfo.text = "$count of ${MapLibrary.LIMIT} maps saved"
        renderPermissions()
        feedText.text = feedLine()
        feedButton.text = act.getString(if (fr) R.string.pos_feed_stop else R.string.pos_feed_start)
        val problems = feedProblems(); ui.setStatus(feedDetail, problems, problems.isNotEmpty())
        val importState = RouteImportJob.state
        if (importRevision != importState.revision) { importRevision = importState.revision; route = store.route() }
        val r = route
        ui.enable(feedButton, true)
        val busy = MapJob.phase != MapJob.Phase.IDLE
        widthSeek.isEnabled = !busy
        val selectedName = library.selected()?.takeIf { store.mapFile.exists() && library.selectedMatches(store.mapFile.readBytes()) }?.name
        routeTitle.text = selectedName ?: if (store.areaMap && store.mapFile.exists()) "Area map" else act.getString(if (r == null) R.string.map_route_title else R.string.map_route_ready)
        routeOptions.visibility = if (r == null) View.GONE else View.VISIBLE
        routeInfo.text = if (store.areaMap && store.mapFile.exists()) "Selected area · OpenStreetMap" else if (r == null) act.getString(R.string.map_route_none) else {
            val km = r.zipWithNext().sumOf { (a, b) -> Geo.haversine(a, b) } / 1000.0
            act.getString(R.string.map_route_info, store.routeName.ifEmpty { "Route" }, String.format(Locale.getDefault(), "%.1f", km))
        }
        val canImport = !importState.running && !busy
        ui.enable(importButton, canImport); ui.enable(pickButton, canImport)
        ui.enable(selectAreaButton, canImport && !fr)
        val err = routeError ?: importState.error
        ui.setStatus(routeStatus, err ?: importState.progress.ifEmpty { if (r != null) "Route ready: ${store.routeName.ifBlank { "Route" }}" else "" }, err != null)
        // The band map file, when one is built, replaces the plain route drawing.
        val file = store.mapFile
        val stamp = if (file.exists()) file.lastModified() to file.length() else null
        if (stamp != mapStamp) {
            mapStamp = stamp
            decodedMap = if (stamp != null) runCatching { MapFile.decode(file.readBytes()) }.getOrNull() else null
            preview.setMap(decodedMap)
            refreshPins()
        }
        val decoded = decodedMap
        // Re-assigning these resets the inline zoom, so only push real changes.
        if (r !== shownRoute) { shownRoute = r; canvas.route = r }
        preview.visibility = if (decoded == null) View.GONE else View.VISIBLE
        canvas.visibility = if (decoded == null) View.VISIBLE else View.GONE
        val stale = decoded != null && !store.areaMap && !isRouteOnly(decoded) && store.builtWidthM != corridorM
        val downloading = MapJob.phase == MapJob.Phase.DOWNLOADING
        val failedDl = MapJob.failed && MapJob.phase == MapJob.Phase.IDLE
        ui.setStatus(status, when {
            downloading || failedDl -> MapJob.message
            decoded == null -> act.getString(R.string.map_band_idle)
            stale -> act.getString(R.string.map_band_stale)
            else -> ""
        }, failedDl)
        val sending0 = MapJob.phase == MapJob.Phase.SENDING
        chip.text = when {
            decoded == null -> act.getString(R.string.map_chip_none)
            downloading -> act.getString(R.string.map_chip_downloading)
            sending0 -> act.getString(R.string.map_chip_sending)
            stale -> act.getString(R.string.map_chip_stale)
            store.overBudget -> String.format(Locale.getDefault(), "%.1f / %d KiB", file.length() / 1024.0, MapFile.BUDGET_BYTES / 1024)
            MapJob.sendMessage.isNotEmpty() && !MapJob.sendFailed -> act.getString(R.string.map_chip_on_band)
            else -> act.getString(R.string.map_chip_ready, String.format(Locale.getDefault(), "%.1f", file.length() / 1024.0), MapFile.BUDGET_BYTES / 1024)
        }
        ui.enable(download, !busy && !importState.running && r != null)
        ui.enable(routeOnly, !busy && !importState.running && r != null)
        ui.setStatus(createStatus, if (downloading || failedDl) MapJob.message else "", failedDl)
        cancelDownload.visibility = if (downloading) View.VISIBLE else View.GONE
        val lines = ArrayList<String>()
        if (decoded != null) {
            if (isRouteOnly(decoded)) lines += "Route only · no surrounding map data."
            if (store.areaMap && decoded.roads.isEmpty() && decoded.waterways.isEmpty() && decoded.waterAreas.isEmpty()) lines += "No mapped roads or waterways were found in this area."
            if (store.areaMap) lines += "Area map · route progress is unavailable."
            val dropped = store.dropped
            if (dropped.isNotEmpty()) lines += act.getString(R.string.map_dropped, dropped.joinToString(", ") { act.getString(act.resources.getIdentifier("map_class_$it", "string", act.packageName)) })
            if (store.droppedWater) lines += act.getString(R.string.map_dropped_water)
            if (!store.includesWaterQuery || !store.includesWaterAreas) lines += act.getString(R.string.map_refresh_water)
            if (store.overBudget) lines += "This map is over the band size limit. Choose fewer layers or a smaller area."
        }
        if (fr) lines += act.getString(R.string.map_live_stop_first)
        ui.setStatus(warn, lines.joinToString("\n"), store.overBudget && decoded != null)
        val canSend = decoded != null && !store.overBudget && !stale && !busy && !importState.running && !fr
        ui.enable(send, canSend)
        ui.enable(layersButton, decoded != null && !busy && !importState.running)
        ui.enable(saveButton, decoded != null && !store.overBudget && !busy && !importState.running && count < MapLibrary.LIMIT)
        ui.enable(libraryButton, !busy && !importState.running)
        // Send to band: the result under the buttons turns green / red and the button glows once, when a send has just finished.
        val sending = MapJob.phase == MapJob.Phase.SENDING
        val done = MapJob.sendRevision != seenSendRevision && !sending
        if (done) { seenSendRevision = MapJob.sendRevision; sendNote = "" }
        when {
            sending -> ui.bandResult(send, sendStatus, MapJob.sendMessage, Ui.Outcome.PENDING)
            sendNote.isNotEmpty() -> { ui.bandResult(send, sendStatus, sendNote, if (sendNoteError) Ui.Outcome.FAIL else Ui.Outcome.PENDING); if (sendNoteError) ui.clearGlow(send) }
            MapJob.sendMessage.isNotEmpty() -> ui.bandResult(send, sendStatus, MapJob.sendMessage, if (MapJob.sendFailed) Ui.Outcome.FAIL else Ui.Outcome.OK, done)
            else -> ui.bandResult(send, sendStatus, "", Ui.Outcome.PENDING)
        }
    }
}
