package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Bundle
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.widget.*
import java.text.DateFormat
import java.util.Date

/**
 * Six tabs behind a bottom bar: Band (the start screen: tiles, shortcuts, band apps and the band settings),
 * Map (route, band map file, live position), To-do (sync with the band) Home (Tuya scenes) Music (library and band transfer) and Storage (free space and the band folder view). Strings are in res/values/strings.xml.
 */
class MainActivity : Activity() {
    private companion object { const val TAB_BAND = 0; const val TAB_MAP = 1; const val TAB_TODO = 2; const val TAB_HOME = 3; const val TAB_MUSIC = 4; const val SETTINGS_SCREEN = 5; const val TAB_STORAGE = 6; const val TAB_EDITION = 7; const val NAV_ON = 0xFFFFFFFF.toInt(); const val NAV_OFF = 0xFF858585.toInt() }
    private lateinit var linkOverlay: TextView
    private lateinit var linkProgress: UsageBar
    private val linkJobListener = object : BandUiJobs.Listener {
        override fun bandJobChanged() { if (!isDestroyed && !isFinishing) renderLinkOverlay() }
    }
    private val linkListener: () -> Unit = { runOnUiThread { if (!isDestroyed && !isFinishing) renderLinkOverlay() } }
    private lateinit var ui: Ui
    private lateinit var todoLists: TodoLists
    private var resumed = false
    private lateinit var storageTab: StorageTab
    private lateinit var mapTab: MapTab
    private lateinit var musicTab: MusicTab
    private lateinit var settings: SettingsScreen
    private lateinit var bandHub: BandHubScreen
    private lateinit var setupGuide: SetupGuide
    private lateinit var homeLayoutCard: HomeLayoutCard
    private var settingsVisible = false
    private val screens = ArrayList<View>()
    private val navItems = ArrayList<Triple<LinearLayout, ImageView, TextView>>()
    private var tab = 0
    private val receiptHandler = android.os.Handler(android.os.Looper.getMainLooper())
    private val receiptRefresh = object : Runnable {
        override fun run() {
            if (::settings.isInitialized) settings.tick()
            BandDataCheckJob.tick(this@MainActivity)
            receiptHandler.postDelayed(this, 1000)
        }
    }
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        AppOpenPolicy.activityAlive = true
        ui = Ui(this)
        tab = savedInstanceState?.getInt("tab", 0) ?: 0
        val provisioning = runCatching { Provisioning.applyIfNeeded(this) }
        val content = FrameLayout(this)
        mapTab = MapTab(this, ui); val map = mapTab.build(); mapTab.restoreState(savedInstanceState)
        todoLists = TodoLists(this, savedInstanceState)
        val todo = todoLists.view(); val home = buildHome(provisioning)
        musicTab = MusicTab(this, ui); val music = musicTab.build()
        settings = SettingsScreen(this, ui, showMap = { select(TAB_MAP) }, replay = { mapTab.startFeed(true) }, onBack = { select(TAB_BAND) }); val set = settings.build()
        setupGuide = SetupGuide(this, ui,
            openSettings = { showBandSettings() },
            openFirmware = { showBandSettings(); settings.showFirmware() },
            openWearable = { openSetupWearable() },
            requestPermissions = { requestSetupPermissions() },
            requestLocation = { requestSetupLocation() },
            openAppPermissions = { openSetupAppSettings() },
            requestBatteryExemption = { requestSetupBattery() },
            openApps = { select(TAB_BAND); bandHub.open(3) },
            postPing = { postSetupPing() })
        bandHub = BandHubScreen(this, ui, { showBandSettings() }, { setupGuide.show() }); val band = bandHub.build()
        bandHub.restorePage(savedInstanceState?.getInt("bandPage", 0) ?: 0)
        storageTab = StorageTab(this, ui)
        val storage = storageTab.build()
        BandMigration.openMigrate = { app, action -> runOnUiThread { if (!isFinishing && !isDestroyed) { select(TAB_STORAGE); storageTab.migrate(app, action) } } }
        ReaderSection.openStorage = { p -> runOnUiThread { if (!isFinishing && !isDestroyed) { select(TAB_STORAGE); storageTab.openFolder(p) } } }
        listOf(band, map, todo, home, music, set, storage).forEach { screens += it; content.addView(it) }
        // The Maker edition's tab (EditionTab in src/maker; none in the standard build): screen 7, last item of the bottom bar.
        EditionTab.build(this, ui)?.let { screens += it; content.addView(it) }
        val nav = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; setBackgroundResource(R.drawable.bg_nav) }
        listOf(R.string.tab_band to R.drawable.ic_nav_band, R.string.tab_map to R.drawable.ic_nav_map, R.string.tab_todo to R.drawable.ic_nav_sync, R.string.tab_home to R.drawable.ic_nav_home, R.string.tab_music to R.drawable.ic_nav_music, R.string.tab_storage to R.drawable.ic_nav_storage).let { if (screens.size > TAB_EDITION) it + (EditionTab.LABEL to EditionTab.ICON) else it }.forEachIndexed { i, (label, icon) ->
            val image = ImageView(this).apply { setImageResource(icon) }
            val caption = ui.text(getString(label), 11f, NAV_OFF)
            val item = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL; gravity = Gravity.CENTER; setPadding(0, ui.dp(12), 0, ui.dp(12))
                setBackgroundResource(R.drawable.bg_row)
                addView(image, LinearLayout.LayoutParams(ui.dp(21), ui.dp(21))); addView(caption, LinearLayout.LayoutParams(-2, -2).apply { topMargin = ui.dp(4) })
                setOnClickListener { openTabHome(navScreen(i)) }
            }
            navItems += Triple(item, image, caption); nav.addView(item, LinearLayout.LayoutParams(0, -2, 1f))
        }
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL; setBackgroundColor(ui.color(R.color.background))
            addView(content, LinearLayout.LayoutParams(-1, 0, 1f)); addView(nav, LinearLayout.LayoutParams(-1, -2))
        }
        linkOverlay = ui.text("", 12f, 0xFFFFCF73.toInt()).apply {
            tag = "band-link-overlay"
            setSingleLine(true); ellipsize = android.text.TextUtils.TruncateAt.END
            gravity = Gravity.CENTER_VERTICAL
            setPadding(ui.dp(16), 0, ui.dp(16), 0)
            setBackgroundColor(0xFF3B2C12.toInt())
            accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE
            visibility = View.GONE
            val icon = getDrawable(R.drawable.ic_link_status)!!.mutate()
            icon.setBounds(0, 0, ui.dp(18), ui.dp(18))
            setCompoundDrawablesRelative(icon, null, null, null)
            compoundDrawablePadding = ui.dp(8)
        }
        linkOverlay.setOnClickListener { BandLink.holder?.let { openLinkHolder(LinkDestination.of(it.label)) } }
        linkProgress = UsageBar(this, 0xFF3B2C12.toInt(), 3).apply { visibility = View.GONE }
        val linkBanner = FrameLayout(this).apply {
            addView(linkOverlay, FrameLayout.LayoutParams(-1, -1))
            addView(linkProgress, FrameLayout.LayoutParams(-1, ui.dp(3), Gravity.BOTTOM))
        }
        val windowRoot = FrameLayout(this).apply {
            addView(root, FrameLayout.LayoutParams(-1, -1))
            addView(linkBanner, FrameLayout.LayoutParams(-1, ui.dp(36), Gravity.TOP))
        }
        setContentView(windowRoot)
        root.setOnApplyWindowInsetsListener { _, insets ->
            val topInset = insets.systemWindowInsetTop
            root.setPadding(insets.systemWindowInsetLeft, topInset, insets.systemWindowInsetRight, 0)
            (linkBanner.layoutParams as FrameLayout.LayoutParams).apply {
                topMargin = topInset; leftMargin = insets.systemWindowInsetLeft; rightMargin = insets.systemWindowInsetRight
                linkBanner.layoutParams = this
            }
            renderLinkOverlay()
            nav.setPadding(0, 0, 0, insets.systemWindowInsetBottom)
            insets
        }
        root.requestApplyInsets()
        select(tab)
        if (savedInstanceState?.getBoolean("settingsVisible") == true) showBandSettings()
        handle(intent)
        if (savedInstanceState == null) setupGuide.showFirstTime()
    }

    private fun openSetupWearable() {
        val intent = packageManager.getLaunchIntentForPackage("com.samsung.android.app.watchmanager")
        if (intent == null) Toast.makeText(this, "Galaxy Wearable is not installed.", Toast.LENGTH_LONG).show()
        else startActivity(intent)
    }

    private fun openSetupAppSettings() {
        val intent = Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS, android.net.Uri.parse("package:$packageName"))
        runCatching { startActivity(intent) }.onFailure { Toast.makeText(this, "Open Android settings for this app.", Toast.LENGTH_LONG).show() }
    }

    private fun requestSetupPermissions() {
        val permissions = mutableListOf<String>()
        if (android.os.Build.VERSION.SDK_INT >= 31) permissions += Manifest.permission.BLUETOOTH_CONNECT
        if (android.os.Build.VERSION.SDK_INT >= 33) permissions += Manifest.permission.POST_NOTIFICATIONS
        val missing = permissions.filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        if (missing.isEmpty()) Toast.makeText(this, "Nearby devices and notification permissions are granted.", Toast.LENGTH_LONG).show()
        else requestPermissions(missing.toTypedArray(), 81)
    }

    private fun requestSetupLocation() {
        // Location first, then "all the time" (Android asks for them one after the other).
        val missing = AppPermissions.missingForGps(this)
        if (AppPermissions.Need.LOCATION !in missing && AppPermissions.Need.BACKGROUND !in missing) Toast.makeText(this, R.string.setup_location_granted, Toast.LENGTH_LONG).show()
        else mapTab.requestAllPermissions()
    }

    private fun requestSetupBattery() {
        val direct = Intent(android.provider.Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, android.net.Uri.parse("package:$packageName"))
        runCatching { startActivity(direct) }.onFailure {
            runCatching { startActivity(Intent(android.provider.Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS)) }
                .onFailure { Toast.makeText(this, "Open Android battery settings for this app.", Toast.LENGTH_LONG).show() }
        }
    }

    private fun postSetupPing(): String {
        val manager = getSystemService(android.app.NotificationManager::class.java)
        if (!manager.areNotificationsEnabled()) { PermissionPrompt.ask(this, AppPermissions.Need.NOTIFICATIONS, R.string.perm_why_notifications); return "Notifications are blocked. Allow them in app settings, then try again." }
        return runCatching {
            BandProof.post(this)
            if (manager.getNotificationChannel("fit3-safe-ping")?.importance == android.app.NotificationManager.IMPORTANCE_NONE)
                "The Safe PING notification channel is blocked. Allow it in app notification settings."
            else "Safe PING posted. Reply PING on the band, then check the receipt below."
        }.getOrElse { "Could not post Safe PING: ${it.message ?: "try again"}." }
    }

    /** Shared across every tab and nested screen; the link owner supplies the task name. */
    private fun renderLinkOverlay() {
        if (!::linkOverlay.isInitialized) return
        val holder = BandLink.holder
        BandPrepare.shownFor(holder)?.let { text ->
            // A band wait (Music index scan) polls in short sessions: one steady line instead of each session appearing and vanishing.
            linkOverlay.text = text; linkOverlay.contentDescription = text; linkOverlay.visibility = View.VISIBLE
            linkProgress.visibility = View.GONE; return
        }
        val job = MusicImportJob.state
        if (holder == null && job != null) {
            linkOverlay.text = getString(R.string.music_import_progress, job.index + 1, job.total, job.percent)
            linkOverlay.contentDescription = linkOverlay.text; linkOverlay.visibility = View.VISIBLE
            linkProgress.visibility = View.VISIBLE; linkProgress.set(job.percent / 100.0, 0xFFFFCF73.toInt()); return
        }
        val percent = holder?.let { h ->
            h.progress ?: BandUiJobs.progress.takeIf { BandUiJobs.running && BandUiJobs.owner == h.label && it >= 0 }
        }
        linkOverlay.text = holder?.let { getString(R.string.band_link_in_use, it.label) + (BandUiJobs.queueText()?.takeIf { BandUiJobs.running && BandUiJobs.owner == holder.label }?.let { " · $it" } ?: "") + (percent?.let { p -> " · $p%" } ?: "") } ?: ""
        linkProgress.visibility = if (percent == null) View.GONE else View.VISIBLE
        if (percent != null) linkProgress.set(percent / 100.0, 0xFFFFCF73.toInt())
        linkOverlay.contentDescription = linkOverlay.text
        linkOverlay.visibility = if (holder == null) View.GONE else View.VISIBLE
    }

    /** The banner leads to the section that holds the band link; the PC tool goes to Settings > Advanced (PC connection). */
    private fun openLinkHolder(d: LinkDestination) {
        when (d) {
            LinkDestination.BAND -> { select(TAB_BAND); bandHub.open(0) }
            LinkDestination.TILES -> { select(TAB_BAND); bandHub.open(1) }
            LinkDestination.SHORTCUTS -> { select(TAB_BAND); bandHub.open(2) }
            LinkDestination.BAND_APPS -> { select(TAB_BAND); bandHub.open(3) }
            LinkDestination.MAP -> select(TAB_MAP)
            LinkDestination.TODO -> select(TAB_TODO)
            LinkDestination.HOME -> select(TAB_HOME)
            LinkDestination.SETTINGS -> showBandSettings()
            LinkDestination.SETTINGS_ADVANCED -> { showBandSettings(); settings.showDebug() }
        }
    }

    /** scripts/band-install opens the app on Settings > Debug (am start --es tab band, single top); a Google Maps link shared to the app goes to the Map tab. */
    override fun onNewIntent(intent: android.content.Intent) { super.onNewIntent(intent); setIntent(intent); handle(intent) }

    private fun handle(intent: android.content.Intent?) {
        if (intent == null) return
        val need = intent.getStringExtra(PermissionPrompt.EXTRA_NEED)?.let { n -> AppPermissions.Need.values().firstOrNull { it.name == n } }
        if (need != null) {
            // A permission notification (PermissionPrompt): Settings > Permissions, its pop-up open with that button blinking.
            intent.removeExtra(PermissionPrompt.EXTRA_NEED)
            showBandSettings(); settings.showPermissions(need)
        }
        else if (intent.getStringExtra("tab") == "todo") {
            val item = intent.getStringExtra(TodoLists.EXTRA_ITEM)
            intent.removeExtra("tab"); intent.removeExtra(TodoLists.EXTRA_ITEM)
            select(TAB_TODO); todoLists.openItem(item)
        }
        else if (intent.getStringExtra("tab") == "map") {
            // From the GPS request notifications (GpsRequest): show the Map tab and, when asked, start the feed from the foreground.
            val start = intent.getBooleanExtra(GpsRequest.EXTRA_START, false)
            intent.removeExtra("tab"); intent.removeExtra(GpsRequest.EXTRA_START)
            select(TAB_MAP); if (start) mapTab.startFeed(false)
        }
        else if (intent.getStringExtra("tab") == "band") { BandInstallService.touch(this); showBandSettings(); settings.showDebug() }
        else if (intent.action == android.content.Intent.ACTION_VIEW && intent.data != null || intent.action == android.content.Intent.ACTION_SEND && intent.type != "text/plain" && sharedStream(intent) != null) {
            // A .f3x opened or shared from a file manager, browser or chat: the Band apps "Add custom app" dialog, with the same checks as its file picker.
            val uri = (if (intent.action == android.content.Intent.ACTION_VIEW) intent.data else sharedStream(intent))!!
            intent.action = null; intent.data = null
            select(TAB_BAND); bandHub.open(3); bandHub.onCustomAppPicked(uri)
        }
        else if (intent.action == android.content.Intent.ACTION_SEND) {
            val text = intent.getStringExtra(android.content.Intent.EXTRA_TEXT)
            intent.action = null
            if (!text.isNullOrBlank()) { select(TAB_MAP); mapTab.importShared(text) }
        }
    }

    @Suppress("DEPRECATION")
    private fun sharedStream(intent: android.content.Intent): android.net.Uri? = intent.getParcelableExtra(android.content.Intent.EXTRA_STREAM) as? android.net.Uri

    override fun onDestroy() { todoLists.destroy(); AppOpenPolicy.activityAlive = false; BandMigration.openMigrate = null; super.onDestroy() }
    override fun onSaveInstanceState(outState: Bundle) { super.onSaveInstanceState(outState); outState.putInt("tab", tab); outState.putBoolean("settingsVisible", settingsVisible); outState.putInt("bandPage", bandHub.savePage()); mapTab.saveState(outState); todoLists.save(outState) }

    private fun showBandSettings() { select(TAB_BAND); settingsVisible = true; screens[TAB_BAND].visibility = View.GONE; screens[SETTINGS_SCREEN].visibility = View.VISIBLE }

    /** Bottom navigation always returns to the chosen section's main page. */
    private fun openTabHome(i: Int) {
        if (labelsOpen && !closeHomeSettings()) return
        if (::homeLayoutCard.isInitialized) homeLayoutCard.reload()
        if (i == TAB_BAND) bandHub.open(0)
        if (i == TAB_TODO) todoLists.home()
        select(i)
    }

    override fun onBackPressed() {
        if (labelsOpen) { closeHomeSettings(); return }
        if (tab == TAB_TODO && todoLists.back()) return
        if (settingsVisible) select(TAB_BAND) else if (tab == TAB_BAND && bandHub.back()) return else if (tab != TAB_BAND) select(TAB_BAND) else super.onBackPressed()
    }

    /** Bottom-bar item to screen: the Settings screen (5) has no item, so Storage and the Maker tab sit one screen further on. */
    private fun navScreen(item: Int) = when (item) { 5 -> TAB_STORAGE; 6 -> TAB_EDITION; else -> item }

    private fun select(i: Int) {
        if (labelsOpen && !closeHomeSettings()) return
        settingsVisible = false
        if (resumed && tab == TAB_TODO && i != TAB_TODO) todoLists.hide()
        val enteringTodo = tab != TAB_TODO && i == TAB_TODO
        tab = i
        if (resumed && enteringTodo) todoLists.show()
        if (i == TAB_STORAGE) storageTab.onShown()
        if (i == TAB_MUSIC) musicTab.onShown()
        if (i == TAB_MAP) mapTab.onShown()
        if (i == TAB_TODO) todoShown()
        if (i == TAB_BAND && ::bandHub.isInitialized) bandHub.render()
        screens.forEachIndexed { n, v -> v.visibility = if (n == i) View.VISIBLE else View.GONE }
        navItems.forEachIndexed { n, (_, image, caption) ->
            val c = if (navScreen(n) == i) NAV_ON else NAV_OFF
            image.setColorFilter(c); caption.setTextColor(c)
        }
    }

    /** Each time the To-do tab is shown: the one-time pending-migration pop-up for the To-do app ([BandMigration.showPromptIfPending]); the local lists screen has no
     *  Ui.screen title for the dot and banner, which the Band apps card and the Storage tab still show. */
    private val todoShown: () -> Unit = { BandMigration.showPromptIfPending(this, BandMigration.TODO.app) }

    // ---- Home control ----
    private fun buildHome(provisioning: Result<Boolean>): View {
        val (scroll, col) = ui.screen(getString(R.string.home_title), getString(R.string.home_subtitle))
        val pill = ui.secondary(getString(R.string.home_settings)) { showLabels() }
        col.addView(ui.titleRow(ui.heading("Band buttons"), null, pill).apply { setPadding(0, 0, 0, ui.dp(8)) })
        if (provisioning.isFailure) col.addView(ui.status().also { ui.setStatus(it, getString(R.string.home_config_invalid), true) })
        else if (provisioning.getOrDefault(false)) col.addView(ui.status().also { ui.setStatus(it, getString(R.string.home_config_imported)) })
        homeLayoutCard = HomeLayoutCard(this, ui)
        col.addView(homeLayoutCard.build())
        return scroll
    }

    private var labelsView: View? = null
    private var labelsOpen = false
    private var homeSettings: HomeSettings? = null

    private fun closeHomeSettings(): Boolean {
        return leaveHomeSettings({ homeSettings?.saveOnExit() != false }) {
            labelsOpen = false
            (labelsView?.parent as? FrameLayout)?.removeView(labelsView)
            labelsView = null
            homeSettings = null
            homeLayoutCard.reload()
        }
    }

    /** Configure cloud credentials and assign a scene to each fixed band command. */
    private fun showLabels() {
        val settingsScreen = HomeSettings(this, ui) { closeHomeSettings() }
        homeSettings = settingsScreen
        val screen = settingsScreen.build()
        screen.setBackgroundColor(ui.color(R.color.background))
        (screens[0].parent as FrameLayout).addView(screen, FrameLayout.LayoutParams(-1, -1))
        labelsView = screen; labelsOpen = true
    }

    override fun onStart() { super.onStart(); NoticeRecovery.reconcile(this); BandLink.listeners.add(linkListener); MusicImportJob.listeners.add(linkListener); BandPrepare.listeners.add(linkListener); BandUiJobs.observe(linkJobListener); renderLinkOverlay(); mapTab.start(); settings.start() }
    override fun onStop() { BandLink.listeners.remove(linkListener); MusicImportJob.listeners.remove(linkListener); BandPrepare.listeners.remove(linkListener); BandUiJobs.remove(linkJobListener); mapTab.stop(); musicTab.stop(); settings.stop(); window.clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); super.onStop() }
    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        mapTab.onPermissionsResult(); settings.onPermissionsResult()
        if (requestCode == 31) todoLists.permissionResult(grantResults.isNotEmpty() && grantResults[0] == PackageManager.PERMISSION_GRANTED)
    }
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: android.content.Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == MapTab.PICK && resultCode == RESULT_OK) data?.data?.let { mapTab.onPicked(it) }
        if (requestCode == MusicTab.PICK && resultCode == RESULT_OK) data?.let { d -> musicTab.onPicked(d.clipData?.let { c -> (0 until c.itemCount).map { c.getItemAt(it).uri } } ?: listOfNotNull(d.data)) }
        if (requestCode == MusicTab.PICK_FOLDER && resultCode == RESULT_OK) data?.data?.let { musicTab.onFolderPicked(it) }
        if (requestCode == FirmwareCard.PICK && resultCode == RESULT_OK) data?.data?.let { settings.onFirmwarePicked(it) }
        if (requestCode == StorageManagerCard.PICK && resultCode == RESULT_OK) data?.data?.let { storageTab.onUploadPicked(it) }
        if (requestCode == StorageManagerCard.PICK_SAVE && resultCode == RESULT_OK) data?.data?.let { storageTab.onSavePicked(it) }
        if (requestCode == ReaderSection.PICK && resultCode == RESULT_OK) data?.data?.let { bandHub.onReaderPicked(it) }
        if (requestCode == BandAppsCard.PICK_CUSTOM && resultCode == RESULT_OK) data?.data?.let { bandHub.onCustomAppPicked(it) }
    }
    override fun onResume() {
        super.onResume()
        resumed = true
        if (tab == TAB_TODO) todoLists.show()
        receiptHandler.removeCallbacks(receiptRefresh)
        receiptHandler.post(receiptRefresh)
        storageTab.onResume(tab == TAB_STORAGE)
        if (tab == TAB_MUSIC) musicTab.onShown()
        if (tab == TAB_MAP) mapTab.onShown()
        if (tab == TAB_TODO) todoShown()
        // A feature that finds a permission missing while the app is on screen opens the pop-up over the current tab (PermissionPrompt).
        PermissionPrompt.foreground = { need -> if (!isFinishing && !isDestroyed) settings.promptPermission(need) }
    }
    override fun onPause() {
        if (labelsOpen) homeSettings?.saveOnExit()
        PermissionPrompt.foreground = null
        receiptHandler.removeCallbacks(receiptRefresh)
        if (tab == TAB_TODO) todoLists.hide()
        resumed = false
        super.onPause()
    }
}
