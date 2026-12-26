package dev.fit3.home

import android.app.Activity
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout

/**
 * The Band tab (the app's start screen) owns its sub-screens so editing a draft never sends it to the band. Opening it sends nothing to the band;
 * the only read is the current watch face picture ([BandFace]), fetched in the background when none is cached or the cache is a day old and the band link is free.
 */
class BandHubScreen(private val act: Activity, private val ui: Ui, private val onSettings: () -> Unit, private val onHelp: () -> Unit) {
    private val root = ui.column()
    private val tiles = TilesCard(act, ui)
    private val apps = BandAppsCard(act, ui)
    private val shortcuts = ShortcutsCard(act, ui) { apps.select(ShortcutsModel.APP_NAME); show(3) }
    private var page = 0
    private var faceImage: ImageView? = null

    fun build(): View { show(0); return root }
    fun savePage(): Int = page
    fun restorePage(saved: Int) { show(saved.coerceIn(0, 3)) }
    fun back(): Boolean { if (page == 3 && apps.back()) return true; if (page == 0) return false; show(0); return true }
    /** 0 = hub, 1 = Tiles, 2 = Shortcuts, 3 = Band apps. */
    fun open(which: Int) { show(which.coerceIn(0, 3)) }
    fun onCustomAppPicked(uri: android.net.Uri) = apps.onCustomAppPicked(uri)
    fun onReaderPicked(uri: android.net.Uri) = apps.onReaderPicked(uri)
    fun render() { when (page) { 0 -> show(0); 1 -> tiles.render(); 2 -> shortcuts.render(); 3 -> apps.render() } }

    private fun show(which: Int) {
        page = which
        faceImage = null
        root.removeAllViews()
        val (scroll, col) = if (which == 0) hub() else ui.subScreen(listOf("", "Tiles", "Shortcuts", "Band apps")[which],
            act.getString(listOf(0, R.string.tiles_subtitle, R.string.shortcuts_subtitle, R.string.bandapps_subtitle)[which]), act.getString(R.string.tab_band)) { back() }
        if (which == 1) {
            scroll.setBackgroundColor(android.graphics.Color.BLACK)
            col.setBackgroundColor(android.graphics.Color.BLACK)
            col.findViewWithTag<View>("subtitle")?.visibility = View.GONE
        }
        if (which == 3) {
            // The app detail takes over the header: the app's name as title, no subtitle.
            val title = col.findViewWithTag<android.widget.TextView>("title"); val subtitle = col.findViewWithTag<View>("subtitle")
            apps.onDetail = { name -> title.text = name ?: "Band apps"; subtitle.visibility = if (name == null) View.VISIBLE else View.GONE }
        }
        if (which != 0) col.addView(when (which) { 1 -> tiles.build(); 2 -> shortcuts.build(); else -> apps.build() })
        if (which == 0) {
            val overlay = FrameLayout(act).apply {
                addView(scroll, FrameLayout.LayoutParams(-1, -1))
                addView(ui.centeredGlyph("?", 12f, R.drawable.bg_outline_help) { onHelp() }.apply {
                    contentDescription = act.getString(R.string.setup_help)
                }, FrameLayout.LayoutParams(ui.dp(48), ui.dp(48), Gravity.TOP or Gravity.END).apply {
                    topMargin = ui.dp(16); marginEnd = ui.dp(8)
                })
            }
            root.addView(overlay, LinearLayout.LayoutParams(-1, -1))
        } else root.addView(scroll, LinearLayout.LayoutParams(-1, -1))
    }

    /** Status chip, title, the framed band preview, then the four hub cards (prototype .hero and .grid). */
    private fun hub(): Pair<android.widget.ScrollView, LinearLayout> {
        val col = ui.column().apply { setPadding(ui.dp(22), ui.dp(14), ui.dp(22), ui.dp(26)) }
        val hero = ui.column().apply { gravity = Gravity.CENTER_HORIZONTAL; setPadding(0, ui.dp(8), 0, ui.dp(14)) }
        val count = BandUiJobs.appTable?.count { it?.name != null }
        if (count != null) hero.addView(ui.chip(act.getString(R.string.band_read, count)))
        hero.addView(ui.text(act.getString(R.string.band_hub_title), 27f, bold = true).apply { gravity = Gravity.CENTER; setPadding(0, ui.dp(12), 0, ui.dp(6)) })
        hero.addView(ui.text(act.getString(R.string.band_hub_subtitle), 15f, ui.color(R.color.text_secondary)).apply { gravity = Gravity.CENTER })
        // The band body is a crop of the Samsung app's own picture (assets/band-visuals/band_frame.png, screen area transparent, 392x562 px with the screen
        // at x 35..349, y 32..535); the face picture sits underneath it, slightly larger than the hole so the bezel covers its edge.
        val bodyW = ui.dp(150); val bodyH = bodyW * 562 / 392; val k = bodyW / 392f
        val face = BandFace.cached(act) ?: runCatching { act.assets.open("band-visuals/default_face.png").use { android.graphics.BitmapFactory.decodeStream(it) } }.getOrNull()
        val img = ImageView(act).apply { scaleType = ImageView.ScaleType.CENTER_CROP; contentDescription = "Band watch face, tap to open Galaxy Wearable" }
        faceImage = img
        if (face != null) img.setImageBitmap(face)
        val fallback = face == null && BandVisuals.tilePreview(img, "Home Controls").also { if (it) img.scaleType = ImageView.ScaleType.FIT_CENTER }   // only if the packaged default picture is also missing
        val body = runCatching { act.assets.open("band-visuals/band_frame.png").use { android.graphics.BitmapFactory.decodeStream(it) } }.getOrNull()
        if ((face != null || fallback) && body != null) {
            val pad = (3 * k).toInt()
            val wrapper = FrameLayout(act).apply {
                layoutParams = LinearLayout.LayoutParams(bodyW, bodyH).apply { topMargin = ui.dp(14); bottomMargin = ui.dp(8) }
                addView(View(act).apply { setBackgroundColor(0xFF000000.toInt()) }, FrameLayout.LayoutParams(((314 + 6) * k).toInt(), ((503 + 6) * k).toInt()).apply { leftMargin = (35 * k).toInt() - pad; topMargin = (32 * k).toInt() - pad })
                val inset = if (face != null) 0 else (6 * k).toInt()
                addView(img, FrameLayout.LayoutParams(((314 + 6) * k).toInt() - 2 * inset, ((503 + 6) * k).toInt() - 2 * inset).apply { leftMargin = (35 * k).toInt() - pad + inset; topMargin = (32 * k).toInt() - pad + inset })
                addView(ImageView(act).apply { setImageBitmap(body); scaleType = ImageView.ScaleType.FIT_XY }, FrameLayout.LayoutParams(-1, -1))
                isClickable = true; setOnClickListener { openWearable() }
            }
            hero.addView(wrapper)
            hero.addView(LinearLayout(act).apply {
                orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER
                setBackgroundResource(R.drawable.bg_outline_pill)
                // Balance the glyph's built-in side bearings against the label's visible edge.
                setPadding(ui.dp(13), 0, ui.dp(19), 0)
                addView(ui.centeredGlyph("↻", 32f, android.R.color.transparent) {}.apply { isClickable = false; minWidth = 0; minimumWidth = 0; importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO }, LinearLayout.LayoutParams(ui.dp(32), -1))
                addView(ui.text(act.getString(R.string.band_refresh), 15f).apply { setPadding(ui.dp(8), 0, 0, 0) })
                contentDescription = act.getString(R.string.band_refresh_description)
                setOnClickListener { refreshFace(manual = true) }
            }, LinearLayout.LayoutParams(-2, ui.dp(48)))
            refreshFace()
        }
        col.addView(hero)
        val labels = listOf("Tiles", "Shortcuts", "Band apps", "Settings")
        val icons = listOf(R.drawable.ic_hub_tiles, R.drawable.ic_hub_shortcuts, R.drawable.ic_hub_apps, R.drawable.ic_hub_settings)
        val tableNow = BandUiJobs.appTable ?: BandAppsCache.load(act)?.table
        val appsRead = tableNow != null && tableNow.any { it?.name != null }
        // Locked until the band apps were read and the Shortcuts app is among them.
        val shortcutsMissing = !appsRead || tableNow!!.none { it?.name == ShortcutsModel.APP_NAME }
        for (row in 0..1) {
            val line = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL }
            for (column in 0..1) {
                val i = row * 2 + column
                val card = LinearLayout(act).apply {
                    orientation = LinearLayout.VERTICAL
                    setBackgroundResource(R.drawable.bg_hub_card); setPadding(ui.dp(18), ui.dp(18), ui.dp(18), ui.dp(18))
                    val icon = ImageView(act).apply { setImageResource(icons[i]); importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO }
                    val off = i == 1 && shortcutsMissing
                    val top = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
                    top.addView(icon, LinearLayout.LayoutParams(ui.dp(40), ui.dp(40)))
                    addView(top, LinearLayout.LayoutParams(-1, -2))
                    addView(View(act), LinearLayout.LayoutParams(1, 0, 1f))
                    addView(ui.text(labels[i] + " ›", 15f, bold = true))
                    if (off) {
                        // Shortcuts app missing on the band: a black and white, lighter card whose tap goes to the app's install page.
                        icon.colorFilter = android.graphics.ColorMatrixColorFilter(android.graphics.ColorMatrix().apply { setSaturation(0f) })
                        background = ui.rounded(0xFF3A3A3A.toInt(), 22)
                        top.addView(View(act), LinearLayout.LayoutParams(0, 1, 1f))
                        top.addView(ui.muted(if (appsRead) "Install app" else "Read apps first").apply { maxLines = 1 })
                    }
                    contentDescription = labels[i] + if (off) (if (appsRead) ", app not installed, open its install page" else ", band apps not read yet, open Band apps") else ""; isClickable = true
                    setOnClickListener { if (i == 3) onSettings() else if (off) { if (appsRead) apps.select(ShortcutsModel.APP_NAME) else apps.back(); show(3) } else { if (i == 2) apps.back(); show(i + 1) } }
                }
                line.addView(card, LinearLayout.LayoutParams(0, ui.dp(110), 1f).apply { if (column > 0) marginStart = ui.dp(10); topMargin = if (row == 0) ui.dp(18) else ui.dp(10) })
            }
            col.addView(line)
        }
        val scroll = android.widget.ScrollView(act).apply { isFillViewport = true; addView(col, android.view.ViewGroup.LayoutParams(-1, -2)) }
        return scroll to col
    }

    private fun openWearable() {
        val intent = act.packageManager.getLaunchIntentForPackage(WEARABLE)
        if (intent == null) { android.widget.Toast.makeText(act, "Galaxy Wearable is not installed.", android.widget.Toast.LENGTH_SHORT).show(); return }
        act.startActivity(intent)
    }

    /** Automatic checks are silent; manual checks report their outcome. On failure the picture shown so far stays (the Home Controls picture is only for when none was ever cached); a face read before comes from the cache. */
    private fun refreshFace(manual: Boolean = false) {
        val now = System.currentTimeMillis()
        if (!manual && (BandFace.cacheAgeMs(act) < BandFace.MAX_AGE_MS || now - lastTry < RETRY_MS)) return
        if (refreshing || BandLink.busy || BandUiJobs.running) {
            if (manual) android.widget.Toast.makeText(act, "Band is busy. Try again shortly.", android.widget.Toast.LENGTH_SHORT).show()
            return
        }
        refreshing = true
        lastTry = now
        val app = act.applicationContext
        Thread {
            val r = runCatching { BandLink.use(app, timeoutMs = 60_000, lockWaitMs = 1_000, who = "Band face") { BandFace.refresh(app, it, reuseUnchanged = true) } }
            r.exceptionOrNull()?.let { android.util.Log.w("BandFace", "refresh failed: $it", it) }
            r.getOrNull()?.let { android.util.Log.i("BandFace", "face $it cached") }
            act.runOnUiThread {
                refreshing = false
                if (!act.isDestroyed && !act.isFinishing) {
                    if (r.isSuccess) BandFace.cached(act)?.let { face ->
                        faceImage?.apply { scaleType = ImageView.ScaleType.CENTER_CROP; setImageBitmap(face) }
                    }
                    if (manual) android.widget.Toast.makeText(act, when { r.getOrNull() == BandFace.ALBUM_ID -> BandFace.CUSTOM_IMAGES; r.isSuccess -> "Watch face refreshed."; r.exceptionOrNull() is BandFace.NoFaceList -> BandFace.UNREGISTERED; else -> "Could not refresh watch face: ${r.exceptionOrNull()?.message}" }, android.widget.Toast.LENGTH_LONG).show()
                }
            }
        }.start()
    }

    private companion object {
        const val WEARABLE = "com.samsung.android.app.watchmanager"
        const val RETRY_MS = 10 * 60 * 1000L
        @Volatile var lastTry = 0L
        @Volatile var refreshing = false
    }
}
