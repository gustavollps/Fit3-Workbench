package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothClass
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.content.BroadcastReceiver
import android.content.Context
import android.content.IntentFilter
import android.provider.Settings
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.text.Editable
import android.text.TextWatcher
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.ScrollView
import android.widget.HorizontalScrollView
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Rect
import android.os.SystemClock
import android.view.ViewTreeObserver
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import java.util.Locale
import java.util.concurrent.atomic.AtomicBoolean

/** Music library, earphone choice, sends and the band listing. */
class MusicTab(private val act: Activity, private val ui: Ui) {
    companion object { const val PICK = 43; const val PICK_FOLDER = 45; const val BT_PERMISSION = 44; const val AUTO_SLOT = "First free slot (automatic)"
        /** A listing this young (and not marked stale) may supply playlist fingerprints without reading each song again; the band checks every member before playing it. */
        const val LIST_TRUST_MS = 10 * 60_000L }
    private val library = MusicLibrary(act.applicationContext)
    private val preview = MusicPreview { _, error ->
        if (!act.isDestroyed && !act.isFinishing) {
            if (error != null) ui.setStatus(status, error, true)
            render()
        }
    }
    private val preferences = act.getSharedPreferences("music_ui", Activity.MODE_PRIVATE)
    private lateinit var results: LinearLayout
    private lateinit var status: TextView
    private lateinit var address: EditText
    private lateinit var search: EditText
    private lateinit var bandSearch: EditText
    private lateinit var add: Button
    private var working = false
    private var importing = false
    private val stopImport = AtomicBoolean(false)
    private val stopQueue = AtomicBoolean(false)
    private var sendingQueue = false
    private val queueControlStates = java.util.WeakHashMap<View, Boolean>()
    private lateinit var bandList: LinearLayout
    private lateinit var playlistList: LinearLayout
    private lateinit var pageContainer: LinearLayout
    private lateinit var nav: LinearLayout
    private lateinit var libraryActions: LinearLayout
    private lateinit var bandActions: LinearLayout
    private lateinit var libraryCard: View
    private lateinit var bandCard: View
    private lateinit var playlistCard: View
    private var page = 0
    private var loadedPlaylists: List<MusicPlaylists.ListEntry>? = null
    private var currentPlaylist: String? = null
    private val removedPlaylistSlots = linkedSetOf<Int>()
    private var bandSlots: List<MusicBand.Slot>? = null
    private var bandAt = 0L
    private var bandStale = false
    init {
        MusicBandCache.load(act.applicationContext)?.let { bandSlots = it.slots; bandAt = it.at; bandStale = it.stale }
        loadedPlaylists = MusicPlaylistCache.load(act.applicationContext)
    }

    private fun saveBand() { bandSlots?.let { MusicBandCache.save(act.applicationContext, MusicBandCache.Snapshot(it, bandAt, bandStale)) } }
    private fun setBand(list: List<MusicBand.Slot>) { bandSlots = list; bandAt = System.currentTimeMillis(); bandStale = false; saveBand() }
    private lateinit var selectedText: TextView
    private lateinit var deviceList: LinearLayout
    private lateinit var deviceStatus: TextView
    private lateinit var scanButton: Button
    private var showAll = false
    private var scanning = false
    private var listMode = 0                  // 0 nothing listed, 1 paired devices, 2 nearby scan
    private var found = mutableListOf<BtDevice>()
    private var pendingScan = false
    private var receiver: BroadcastReceiver? = null
    private val selectedTracks = linkedSetOf<String>()
    private val selectedBandSlots = linkedSetOf<Int>()
    private var libraryArtists = false
    private var chosenArtist: String? = null
    private var bandArtists = false
    private var chosenBandArtist: String? = null
    private var editingPlaylist: String? = null
    private var codec = MusicCodec.values().firstOrNull { it.name == preferences.getString("codecName", null) } ?: MusicCodec.OPUS_96

    fun build(): View {
        // Keep the section switcher visible while the selected section scrolls.
        val root = ui.column()
        val header = ui.column().apply { setPadding(ui.dp(22), ui.dp(18), ui.dp(22), 0) }
        header.addView(ui.eyebrow("FIT3 COMPANION"))
        header.addView(ui.text("Music", 27f, bold = true).apply { setPadding(0, ui.dp(8), 0, ui.dp(2)) })
        header.addView(ui.muted("Keep music on your phone and send tracks to your band."))
        nav = ui.column()
        root.addView(header)
        pageContainer = ui.column().apply { setPadding(ui.dp(22), 0, ui.dp(22), ui.dp(24)) }
        root.addView(ScrollView(act).apply { isFillViewport = true; addView(pageContainer) }, LinearLayout.LayoutParams(-1, 0, 1f))
        libraryActions = ui.column().apply { setPadding(ui.dp(16), 0, ui.dp(16), 0); setBackgroundColor(0xFF202020.toInt()) }
        bandActions = ui.column().apply { setPadding(ui.dp(16), 0, ui.dp(16), 0); setBackgroundColor(0xFF202020.toInt()) }
        root.addView(libraryActions); root.addView(bandActions)
        status = ui.status()
        pageContainer.addView(status)
        add = ui.primary("Add MP3") { addClicked() }
        search = ui.input("Search songs or artists").apply {
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) { render() }
                override fun afterTextChanged(s: Editable?) {}
            })
        }
        results = ui.column()
        val codecChoice = ui.selector("Convert new tracks to", MusicCodec.values().map { it.label }, { codec.ordinal }) {
            codec = MusicCodec.values()[it]; preferences.edit().putString("codecName", codec.name).apply()
        }
        val libraryTop = LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
            addView(codecChoice, LinearLayout.LayoutParams(0, ui.dp(44), 1f))
            addView(add, LinearLayout.LayoutParams(-2, ui.dp(44)).apply { marginStart = ui.dp(8) })
        }
        libraryTop.visibility = View.GONE
        val addToggle = ui.secondary("Add ♫") { libraryTop.visibility = if (libraryTop.visibility == View.VISIBLE) View.GONE else View.VISIBLE }
        val libraryHeader = LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
            addView(ui.heading("Music library"), LinearLayout.LayoutParams(0, -2, 1f))
            addView(addToggle, LinearLayout.LayoutParams(-2, ui.dp(44)))
        }
        libraryCard = ui.card(libraryHeader, ui.muted("Add music, select songs, and send to your band."), libraryTop, search, results)
        pageContainer.addView(libraryCard)
        bandList = ui.column()
        val refresh = ui.secondary("⟳   Refresh from band") { refreshBand() }
        bandSearch = ui.input("Search songs or artists").apply {
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) { renderBand() }
                override fun afterTextChanged(s: Editable?) {}
            })
        }
        bandCard = ui.card(ui.heading("On the band"), ui.muted("Music currently on your band."), DesyncChip(act, ui, setOf(BandSection.MUSIC, BandSection.PLAYLISTS)).view, refresh, bandSearch, bandList)
        pageContainer.addView(bandCard)
        playlistList = ui.column()
        playlistCard = ui.card(ui.heading("Playlists"), ui.muted("Manage playlists and their songs. Cached on this phone; refresh to check the band."), DesyncChip(act, ui, setOf(BandSection.PLAYLISTS)).view, playlistList)
        pageContainer.addView(playlistCard)

        address = ui.input("AA:BB:CC:DD:EE:FF").apply { setText(preferences.getString("headphone_address", "")) }
        selectedText = ui.muted("")
        deviceStatus = ui.status(); deviceList = ui.column()
        val paired = ui.secondary("Paired devices") { showPaired() }
        scanButton = ui.secondary("Scan nearby") { scanNearby() }
        val settingsButton = ui.secondary("Bluetooth settings") {
            try { act.startActivity(Intent(Settings.ACTION_BLUETOOTH_SETTINGS)) } catch (_: Exception) { ui.setStatus(deviceStatus, "Could not open Bluetooth settings.", true) }
        }
        val manualButton = ui.secondary("Enter address") { showManualAddress() }
        fun actionRow(first: Button, second: Button) = LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL
            listOf(first, second).forEachIndexed { i, button ->
                button.setPadding(ui.dp(6), 0, ui.dp(6), 0)
                button.setAutoSizeTextTypeUniformWithConfiguration(11, 14, 1, android.util.TypedValue.COMPLEX_UNIT_SP)
                addView(button, LinearLayout.LayoutParams(0, ui.dp(44), 1f).apply {
                    topMargin = ui.dp(8); if (i == 1) marginStart = ui.dp(8)
                })
            }
        }
        val earDetails = ui.column().apply {
            addView(ui.muted("Choose your earphones or add them by address."))
            addView(actionRow(paired, scanButton))
            addView(actionRow(settingsButton, manualButton))
            addView(deviceStatus); addView(deviceList)
        }
        // Keep the selector and library usable when the device list is expanded.
        val earDetailsScroll = object : ScrollView(act) {
            override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
                val limit = if (MeasureSpec.getMode(heightMeasureSpec) == MeasureSpec.UNSPECIFIED) ui.dp(180)
                    else minOf(MeasureSpec.getSize(heightMeasureSpec), ui.dp(180))
                super.onMeasure(widthMeasureSpec, MeasureSpec.makeMeasureSpec(limit, MeasureSpec.AT_MOST))
            }
        }.apply { visibility = View.GONE; addView(earDetails) }
        val arrow = ui.text("›", 28f, ui.color(R.color.text_secondary))
        val earHeader = LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; minimumHeight = ui.dp(44)
            addView(HeadphonesIcon(), LinearLayout.LayoutParams(ui.dp(32), ui.dp(32)))
            addView(ui.column().apply { addView(ui.text("Earphones", 16f, bold = true)); addView(selectedText) }, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = ui.dp(14) })
            addView(arrow)
            setOnClickListener { val open = earDetailsScroll.visibility != View.VISIBLE; earDetailsScroll.visibility = if (open) View.VISIBLE else View.GONE; arrow.text = if (open) "⌄" else "›" }
        }
        header.addView(ui.card(earHeader, earDetailsScroll).apply { setPadding(ui.dp(16), ui.dp(8), ui.dp(16), ui.dp(8)) })
        header.addView(nav)
        renderSelected(); renderBand(); renderPlaylists(); render(); selectPage(0)
        return root
    }

    private fun musicPrimary(label: String, action: () -> Unit): Button = ui.primary(label, action)

    private fun showManualAddress() {
        (address.parent as? ViewGroup)?.removeView(address)
        address.error = null
        val content = ui.column().apply {
            setPadding(ui.dp(24), 0, ui.dp(24), 0)
            addView(ui.muted("Enter the Bluetooth address of your earphones."))
            addView(address)
        }
        val dialog = AlertDialog.Builder(act).setTitle("Enter address").setView(content)
            .setNegativeButton("Cancel", null).setPositiveButton("Save", null).create()
        dialog.setOnShowListener {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
                val value = PairedDevices.normalize(address.text.toString())
                if (value == null) address.error = "Use the format AA:BB:CC:DD:EE:FF"
                else {
                    if (chooseDevice(value, null)) dialog.dismiss()
                }
            }
        }
        dialog.show()
    }

    private fun selectPage(which: Int) {
        page = which
        libraryCard.visibility = if (which == 0) View.VISIBLE else View.GONE
        bandCard.visibility = if (which == 1) View.VISIBLE else View.GONE
        playlistCard.visibility = if (which == 2) View.VISIBLE else View.GONE
        libraryActions.visibility = if (which == 0 && selectedTracks.isNotEmpty()) View.VISIBLE else View.GONE
        bandActions.visibility = if (which == 1 && selectedBandSlots.isNotEmpty()) View.VISIBLE else View.GONE
        nav.removeAllViews()
        val row = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; background = ui.rounded(0xFF292929.toInt(), 24) }
        listOf("Music library", "On the band", "Playlists").forEachIndexed { i, title ->
            row.addView(ui.text(title, 15f, if (i == page) 0xFF000000.toInt() else ui.color(R.color.text), bold = i == page).apply {
                gravity = Gravity.CENTER; minHeight = ui.dp(44); maxLines = 1
                setAutoSizeTextTypeUniformWithConfiguration(12, 15, 1, android.util.TypedValue.COMPLEX_UNIT_SP)
                if (i == page) background = ui.rounded(ui.color(R.color.text), 24)
                setOnClickListener { selectPage(i) }
                contentDescription = "$title${if (i == page) ", selected" else ""}"
            }, LinearLayout.LayoutParams(0, ui.dp(44), 1f))
        }
        nav.addView(row, LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(12) })
    }

    private inner class HeadphonesIcon : View(act) {
        private val pen = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = android.graphics.Color.WHITE; style = Paint.Style.STROKE; strokeWidth = ui.dp(2).toFloat(); strokeCap = Paint.Cap.ROUND }
        override fun onDraw(c: Canvas) {
            val w = width.toFloat(); val h = height.toFloat()
            c.drawArc(w*.18f, h*.10f, w*.82f, h*.78f, 180f, 180f, false, pen)
            c.drawRoundRect(w*.13f, h*.48f, w*.29f, h*.82f, w*.07f, w*.07f, pen)
            c.drawRoundRect(w*.71f, h*.48f, w*.87f, h*.82f, w*.07f, w*.07f, pen)
        }
    }

    private inner class SelectionMark(var checked: Boolean) : View(act) {
        private val pen = Paint(Paint.ANTI_ALIAS_FLAG)
        override fun onDraw(c: Canvas) {
            val x = width / 2f; val y = height / 2f; val radius = ui.dp(12).toFloat()
            pen.color = if (checked) 0xFF39C5F4.toInt() else 0xFFAAAAAA.toInt()
            pen.style = if (checked) Paint.Style.FILL else Paint.Style.STROKE; pen.strokeWidth = ui.dp(2).toFloat()
            c.drawCircle(x, y, radius, pen)
            if (checked) {
                pen.color = android.graphics.Color.BLACK; pen.style = Paint.Style.STROKE; pen.strokeWidth = ui.dp(2).toFloat(); pen.strokeCap = Paint.Cap.ROUND
                c.drawLine(x-ui.dp(6), y, x-ui.dp(2), y+ui.dp(4), pen); c.drawLine(x-ui.dp(2), y+ui.dp(4), x+ui.dp(6), y-ui.dp(5), pen)
            }
        }
    }

    /** Scroll only visible overflowing lines; pause at each edge and stop when detached. */
    private inner class ScrollingLine(content: TextView) : HorizontalScrollView(act) {
        private val visibleRect = Rect()
        private var scheduled = false
        private var startedAt = 0L
        private val scrollListener = ViewTreeObserver.OnScrollChangedListener {
            if (isShown && getGlobalVisibleRect(visibleRect) && getChildAt(0).width > width) schedule()
        }
        private val step = object : Runnable {
            override fun run() {
                val overflow = (getChildAt(0).width - width).coerceAtLeast(0)
                if (!isAttachedToWindow || !isShown || !getGlobalVisibleRect(visibleRect) || overflow == 0) {
                    scheduled = false; startedAt = 0L
                    if (overflow == 0) scrollTo(0, 0)
                    return
                }
                val now = SystemClock.uptimeMillis()
                if (startedAt == 0L) startedAt = now
                val travel = (overflow * 1000L / ui.dp(28).coerceAtLeast(1)).coerceAtLeast(1L)
                val hold = 900L
                val phase = (now - startedAt) % (2 * (hold + travel))
                val x = when {
                    phase < hold -> 0
                    phase < hold + travel -> (overflow * (phase - hold) / travel).toInt()
                    phase < 2 * hold + travel -> overflow
                    else -> (overflow * (2 * (hold + travel) - phase) / travel).toInt()
                }
                scrollTo(x, 0)
                postDelayed(this, 40L)
            }
        }
        init {
            isHorizontalScrollBarEnabled = false
            isFillViewport = true
            content.maxLines = 1; content.ellipsize = null
            addView(content, ViewGroup.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        }
        private fun schedule() {
            if (!scheduled && isAttachedToWindow) { scheduled = true; post(step) }
        }
        override fun onAttachedToWindow() {
            super.onAttachedToWindow()
            viewTreeObserver.addOnScrollChangedListener(scrollListener)
            schedule()
        }
        override fun onDetachedFromWindow() {
            viewTreeObserver.removeOnScrollChangedListener(scrollListener)
            removeCallbacks(step); scheduled = false; startedAt = 0L
            super.onDetachedFromWindow()
        }
        override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
            super.onSizeChanged(w, h, oldw, oldh)
            schedule()
        }
    }

    private fun songRow(title: String, subtitle: String, selected: Boolean, previewTrack: MusicTrack? = null, onBand: Boolean = false, toggle: () -> Boolean): View {
        val mark = SelectionMark(selected)
        val row = LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; minimumHeight = ui.dp(55)
            addView(mark, LinearLayout.LayoutParams(ui.dp(38), ui.dp(44)))
            addView(ui.column().apply {
                addView(ScrollingLine(ui.text(title, 15f, bold = true).apply {
                    if (onBand) {
                        val icon = act.getDrawable(R.drawable.ic_music_on_band)!!
                        icon.setBounds(0, 0, ui.dp(18), ui.dp(24))
                        text = android.text.SpannableString("$title  \uFFFC").apply {
                            setSpan(android.text.style.ImageSpan(icon, android.text.style.ImageSpan.ALIGN_BOTTOM), length - 1, length, android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
                        }
                    }
                }))
                addView(ScrollingLine(ui.muted(subtitle)))
            }, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = ui.dp(10) })
            if (previewTrack != null && previewTrack.codec.isOpus) {
                val playing = preview.playingId == previewTrack.id
                addView(ui.text(if (playing) "■" else "▶", 20f).apply {
                    gravity = Gravity.CENTER
                    contentDescription = "${if (playing) "Stop" else "Play"} ${previewTrack.title}"
                    setOnClickListener {
                        if (playing) preview.stop() else preview.play(previewTrack.id, previewTrack.file)
                        render()
                    }
                }, LinearLayout.LayoutParams(ui.dp(48), ui.dp(48)))
            }
            contentDescription = "$title, $subtitle${if (onBand) ", on the band" else ""}, ${if (selected) "selected" else "not selected"}"
            setOnClickListener {
                if (!working) { val value = toggle(); mark.checked = value; mark.invalidate(); contentDescription = "$title, $subtitle${if (onBand) ", on the band" else ""}, ${if (value) "selected" else "not selected"}" }
            }
        }
        return row
    }

    private fun artistHeading(artist: String) = ui.text(artist, 15f, bold = true).apply {
        background = ui.rounded(ui.color(R.color.surface_raised), 6); setPadding(ui.dp(6), ui.dp(3), ui.dp(6), ui.dp(3))
        layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(7) }
    }

    private fun artistRow(artist: String, count: Int, onClick: () -> Unit = { chosenArtist = artist; render() }): View {
        val countLabel = if (count == 1) "1 song" else "$count songs"
        return LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
            minimumHeight = ui.dp(68); setPadding(0, ui.dp(5), 0, ui.dp(5))
            addView(ui.text(artist.take(1).uppercase(Locale.ROOT), 17f, 0xFF39C5F4.toInt(), bold = true).apply {
                gravity = Gravity.CENTER; background = ui.rounded(0xFF20282B.toInt(), 24)
                importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
            }, LinearLayout.LayoutParams(ui.dp(44), ui.dp(44)))
            addView(ui.column().apply {
                addView(ui.text(artist, 16f, bold = true).apply { maxLines = 1; ellipsize = android.text.TextUtils.TruncateAt.END })
                addView(ui.muted(countLabel))
            }, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = ui.dp(12) })
            addView(ui.text("›", 26f, ui.color(R.color.text_secondary)).apply {
                gravity = Gravity.CENTER; importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
            }, LinearLayout.LayoutParams(ui.dp(32), ui.dp(48)))
            contentDescription = "$artist, $countLabel, open artist"
            isEnabled = !working
            setOnClickListener { if (!working) onClick() }
        }
    }

    private fun artistBack(artist: String, onClick: () -> Unit = { chosenArtist = null; render() }): View = LinearLayout(act).apply {
        orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
        minimumHeight = ui.dp(52); setPadding(0, ui.dp(4), 0, ui.dp(4))
        addView(ui.text("‹", 28f).apply { gravity = Gravity.CENTER }, LinearLayout.LayoutParams(ui.dp(30), ui.dp(44)))
        addView(ui.column().apply {
            addView(ui.text("Artists", 12f, bold = true))
            addView(ui.text(artist, 16f, bold = true).apply { maxLines = 1; ellipsize = android.text.TextUtils.TruncateAt.END })
        }, LinearLayout.LayoutParams(0, -2, 1f))
        contentDescription = "Back to artists, $artist"
        setOnClickListener { onClick() }
    }

    private var seenCaches = BandCaches.revision
    /** A "Check band data" run (or the automatic check) replaced the stored listing: take it, and forget the playlists read earlier. */
    private fun syncCaches() {
        if (seenCaches == BandCaches.revision) return
        seenCaches = BandCaches.revision
        MusicBandCache.load(act.applicationContext)?.let { bandSlots = it.slots; bandAt = it.at; bandStale = it.stale }
        loadedPlaylists = MusicPlaylistCache.load(act.applicationContext)
    }

    /** Raises the desync flag when [e] shows that the phone's copy of the band's music differs from the band. [any]: also for a failure part-way through writes (the slots' content is then uncertain). */
    private fun noteDesync(e: Throwable, any: Boolean = false) {
        val ctx = act.applicationContext
        when {
            e is MusicBand.ListingChanged -> DesyncStore.flag(ctx, BandSection.MUSIC, e.message ?: "a slot is not as listed")
            e is PlaylistChanged -> DesyncStore.flag(ctx, BandSection.PLAYLISTS, e.message ?: "a playlist is not as read")
            any && e is BandFiles.BandException && e !is LinkException && e !is BandFiles.WriteNotStarted -> DesyncStore.flag(ctx, BandSection.MUSIC, "a band operation stopped part-way: ${e.message}")
        }
    }
    private class PlaylistChanged(message: String) : BandFiles.BandException(message)

    private fun renderBand() {
        syncCaches()
        if (!::bandList.isInitialized) return
        bandList.removeAllViews()
        val actions = bandActions
        fun updateActions() {
            actions.removeAllViews()
            actions.visibility = if (page == 1 && selectedBandSlots.isNotEmpty()) View.VISIBLE else View.GONE
            if (selectedBandSlots.isEmpty()) return
            val create = musicPrimary(if (editingPlaylist == null) "Create playlist (${selectedBandSlots.size})" else "Save $editingPlaylist (${selectedBandSlots.size})") { namePlaylist(editingPlaylist) }
            val remove = ui.secondary("Remove (${selectedBandSlots.size})") { removeBandSelected() }
            val clear = ui.secondary("Clear") { selectedBandSlots.clear(); editingPlaylist = null; renderBand() }
            listOf(create, remove, clear).forEach { ui.enable(it, !working) }
            actions.addView(ui.row(create, remove, clear, gravity = Gravity.START))
        }
        updateActions()
        val slots = bandSlots
        if (slots == null) { bandList.addView(ui.muted("Refresh to see the songs on the band.")); return }
        val readTime = java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM, java.text.DateFormat.SHORT).format(java.util.Date(bandAt))
        bandList.addView(ui.muted("Last read $readTime" + if (bandStale) " · Songs may have changed. Refresh before selecting." else ""))
        val query = bandSearch.text.toString().trim().lowercase(Locale.ROOT)
        val allSongs = slots.filter { it.state == MusicBand.State.TRACK && it.track != null }
        val songs = allSongs.filter { it.track!!.title.lowercase(Locale.ROOT).contains(query) || it.track.artist.lowercase(Locale.ROOT).contains(query) }
        val all = if (!bandArtists) musicPrimary("All songs") { bandArtists = false; chosenBandArtist = null; renderBand() } else ui.secondary("All songs") { bandArtists = false; chosenBandArtist = null; renderBand() }
        val artists = if (bandArtists) musicPrimary("Artists") { bandArtists = true; chosenBandArtist = null; renderBand() } else ui.secondary("Artists") { bandArtists = true; chosenBandArtist = null; renderBand() }
        ui.enable(all, !working); ui.enable(artists, !working)
        bandList.addView(ui.row(all, artists, gravity = Gravity.START))
        chosenBandArtist?.let { artist -> bandList.addView(artistBack(artist) { chosenBandArtist = null; renderBand() }) }
        if (songs.isEmpty()) { bandList.addView(ui.muted(if (allSongs.isEmpty()) "No songs on the band." else "No matching songs or artists.")); return }
        if (bandArtists && chosenBandArtist == null) {
            songs.groupBy { it.track!!.artist.ifBlank { "Unknown artist" } }.entries.sortedWith(compareBy({ it.key.lowercase(Locale.ROOT) }, { it.key })).forEach { (artist, tracks) ->
                bandList.addView(artistRow(artist, tracks.size) { chosenBandArtist = artist; renderBand() })
                bandList.addView(View(act).apply { setBackgroundColor(0xFF3C3C3C.toInt()) }, LinearLayout.LayoutParams(-1, ui.dp(1)))
            }
            return
        }
        songs.filter { chosenBandArtist == null || it.track!!.artist.ifBlank { "Unknown artist" } == chosenBandArtist }.groupBy { it.track!!.artist.ifBlank { "Unknown artist" } }.forEach { (group, tracks) ->
          if (chosenBandArtist == null) bandList.addView(artistHeading(group))
          tracks.forEach { s ->
            val t = s.track!!; val artist = t.artist.ifBlank { "Unknown artist" }
            bandList.addView(songRow(t.title, "$artist · ${MusicBand.clock(t.durationMs)} · ${BandSpace.size(s.fileBytes)}", s.slot in selectedBandSlots) {
                if (!selectedBandSlots.add(s.slot)) selectedBandSlots.remove(s.slot)
                updateActions(); s.slot in selectedBandSlots
            })
        }
        }
        updateActions()
    }

    private fun renderPlaylists() {
        syncCaches()
        if (!::playlistList.isInitialized) return
        playlistList.removeAllViews()
        val create = ui.secondary("Create playlist") { selectedBandSlots.clear(); editingPlaylist = null; renderBand(); selectPage(1) }
        val read = ui.secondary("Refresh playlists") { loadPlaylists() }
        ui.enable(create, !working); ui.enable(read, !working)
        playlistList.addView(LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL
            listOf(create, read).forEachIndexed { i, button ->
                button.setPadding(ui.dp(6), 0, ui.dp(6), 0)
                button.setAutoSizeTextTypeUniformWithConfiguration(11, 14, 1, android.util.TypedValue.COMPLEX_UNIT_SP)
                addView(button, LinearLayout.LayoutParams(0, ui.dp(44), 1f).apply { if (i == 1) marginStart = ui.dp(8) })
            }
        })
        val lists = loadedPlaylists
        if (lists == null) {
            val initialize = ui.secondary("Initialize playlists") { initializePlaylists() }
            ui.enable(initialize, !working); playlistList.addView(initialize)
        }
        if (lists == null) playlistList.addView(ui.muted("Read playlists from the band to view and edit them."))
        else if (lists.isEmpty()) playlistList.addView(ui.muted("No playlists yet. Select songs on the band to create one."))
        else {
            val index = lists.indexOfFirst { it.name == currentPlaylist }.coerceAtLeast(0)
            val selected = lists[index]; currentPlaylist = selected.name
            playlistList.addView(ui.selector("Choose playlist", lists.map { it.name }, { index }) { currentPlaylist = lists[it].name; removedPlaylistSlots.clear(); renderPlaylists() })
            playlistList.addView(ui.text("Songs in ${selected.name} (${selected.songs.size})", 14f, ui.color(R.color.text_secondary), bold = true).apply { setPadding(0, ui.dp(12), 0, ui.dp(4)) })
            val save = musicPrimary("Save changes") { savePlaylistChanges(selected) }
            val edit = ui.secondary("Add songs") { editPlaylist(selected) }
            val delete = ui.secondary("Delete") { deletePlaylist(selected.name) }
            listOf(save, edit, delete).forEach { ui.enable(it, !working) }
            playlistList.addView(ui.row(save, edit, delete, gravity = Gravity.START))
            selected.songs.forEach { entry ->
                val track = bandSlots?.firstOrNull { it.slot == entry.slot }?.track
                val title = track?.title ?: "Song in slot ${entry.slot + 1}"
                val subtitle = track?.artist ?: "Refresh band songs to see details"
                playlistList.addView(songRow(title, subtitle, entry.slot !in removedPlaylistSlots) {
                    if (!removedPlaylistSlots.add(entry.slot)) removedPlaylistSlots.remove(entry.slot)
                    entry.slot !in removedPlaylistSlots
                })
            }
        }

    }

    private fun loadPlaylists() {
        var loaded = emptyList<MusicPlaylists.ListEntry>()
        runWork("Reading playlists…", onSuccess = { loadedPlaylists = loaded; MusicPlaylistCache.save(act.applicationContext, loaded); removedPlaylistSlots.clear(); renderPlaylists() }, onFinish = { renderPlaylists() }) {
            loaded = BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Read playlists") { playlists(it) }
            DesyncStore.clear(act.applicationContext, BandSection.PLAYLISTS)
            "Read ${loaded.size} playlists."
        }
    }

    private fun savePlaylistChanges(original: MusicPlaylists.ListEntry) {
        if (removedPlaylistSlots.isEmpty()) { ui.setStatus(status, "No playlist changes to save."); return }
        val removed = removedPlaylistSlots.toSet()
        runWork("Saving playlist…", onSuccess = { loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); removedPlaylistSlots.clear(); renderPlaylists() }) {
            BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Save playlist") { files ->
                val latest = playlists(files, 0, 30)
                if (latest.firstOrNull { it.name == original.name } != original)
                    throw PlaylistChanged("The playlist changed on the band. Refresh playlists before saving.")
                writePlaylists(files, latest.map { if (it.name == original.name) it.copy(songs = it.songs.filterNot { song -> song.slot in removed }) else it }, 30)
            }
            "Saved ${original.name}. Refresh playlists to see it."
        }
    }

    private fun editPlaylist(list: MusicPlaylists.ListEntry) {
        if (bandSlots == null || bandStale) { ui.setStatus(status, "Refresh the band songs before editing a playlist.", true); return }
        var matched = emptyList<Int>()
        runWork("Checking playlist songs…", afterBand = true, onSuccess = {
            selectedBandSlots.clear(); selectedBandSlots.addAll(matched); editingPlaylist = list.name
            renderBand(); selectPage(1); ui.setStatus(status, "Adjust the selection, then save ${list.name}. ${list.songs.size - matched.size} missing or changed songs were not selected.")
        }) {
            val kept = list.songs.filterNot { it.slot in removedPlaylistSlots }
            val trusted = listFresh()
            matched = kept.withIndex().mapNotNull { (i, entry) ->
                // A listing read minutes ago in this app carries each song's fingerprint (taken from the block its header read already received), so no band
                // session is needed to pre-select the members; the band checks every member again before playing it. Anything else is read from the band.
                val listed = if (trusted) bandSlots?.firstOrNull { it.slot == entry.slot } else null
                if (listed != null && (listed.state != MusicBand.State.TRACK || listed.fingerprint != null))
                    return@mapNotNull if (listed.fingerprint == entry) entry.slot else null
                if (trusted && bandSlots?.any { it.slot == entry.slot } == false) return@mapNotNull null      // beyond the listed slots: no such song
                BandLink.use(act.applicationContext, timeoutMs = 3 * 60_000L, who = "Check playlist song") { files ->
                    BandLink.reportProgress(i * 100 / kept.size)
                    val got = files.readPrefix(MusicTransfer.path(entry.slot), 4096)
                    if (got != null && got.second > 4096) Thread.sleep(2300)
                    BandLink.reportProgress((i + 1) * 100 / kept.size)
                    if (got != null && MusicPlaylists.fingerprint(entry.slot, got.first) == entry) entry.slot else null
                }
            }
            "Checked ${list.songs.size} playlist songs."
        }
    }

    private fun deletePlaylist(name: String) {
        AlertDialog.Builder(act).setTitle("Delete $name?").setMessage("This removes the playlist, not its songs.")
            .setNegativeButton("Cancel", null).setPositiveButton("Delete") { _, _ ->
                runWork("Deleting playlist…", onSuccess = { loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); renderPlaylists() }) {
                    BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Delete playlist") { files -> writePlaylists(files, playlists(files, 0, 30).filterNot { it.name == name }, 30) }
                    "Deleted $name. Refresh playlists."
                }
            }.show()
    }

    private fun initializePlaylists() {
        AlertDialog.Builder(act).setTitle("Initialize playlists?")
            .setMessage("This replaces all playlists on the band with an empty list, including any playlists that could not be read. It does not remove songs.")
            .setNegativeButton("Cancel", null).setPositiveButton("Initialize") { _, _ ->
                runWork("Initializing playlists…", onSuccess = { loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); renderPlaylists() }) {
                    BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Initialize playlists") { writePlaylists(it, emptyList(), 0) }
                    "Playlists initialized."
                }
            }.show()
    }

    /** Reads the playlist file; its progress fills [from]..[to] percent of the holder's operation. */
    private fun playlists(files: BandFiles, from: Int = 0, to: Int = 100): List<MusicPlaylists.ListEntry> {
        val data = files.read(MusicPlaylists.PATH, MusicPlaylists.MAX_BYTES, BandLink.rangeCallback(from, to))
            ?: run {
                MusicPlaylistCache.clear(act.applicationContext)
                throw BandFiles.BandException("Cannot read playlists. Use Initialize playlists to create or reset the list; this may erase existing playlists.")
            }
        return try { MusicPlaylists.decode(data) } catch (e: Exception) {
            MusicPlaylistCache.clear(act.applicationContext)
            throw BandFiles.BandException("Playlists could not be read (${e.message}). Use Initialize playlists to reset them; this erases existing playlists.")
        }
    }

    /** Writes the playlist file after a read that ended at [from]; the write and its read-back fill [from]..[to] percent. */
    private fun writePlaylists(files: BandFiles, lists: List<MusicPlaylists.ListEntry>, from: Int, to: Int = 100) =
        run {
            MusicPlaylistCache.clear(act.applicationContext)
            MusicPlaylists.writeVerified(files, lists) { p -> BandLink.reportRange(from, to, p, 100) }
            MusicPlaylistCache.save(act.applicationContext, lists)
        }

    /** Invalidate references before a slot changes, on the caller's session; never write a song when the catalog is unreadable. [from]..[to]: this step's share of the caller's operation. */
    private fun invalidateSlot(files: BandFiles, slot: Int, from: Int = 0, to: Int = 100) {
        val mid = from + (to - from) * 2 / 5
        val before = playlists(files, from, mid)
        val after = before.map { it.copy(songs = it.songs.filterNot { entry -> entry.slot == slot }) }
        if (after != before) writePlaylists(files, after, mid, to) else BandLink.reportProgress(to)
    }

    /** True when the band listing on screen was read by this app minutes ago and nothing here has changed the band since: its fingerprints may stand in for a per-song read. */
    private fun listFresh() = bandSlots != null && !bandStale && !DesyncStore.isFlagged(act.applicationContext, BandSection.MUSIC) && System.currentTimeMillis() - bandAt in 0..LIST_TRUST_MS

    private fun namePlaylist(existingName: String? = null) {
        if (selectedBandSlots.isEmpty()) return
        if (bandStale) { ui.setStatus(status, "Refresh the band songs before saving a playlist.", true); return }
        val input = ui.input("Playlist name"); if (existingName != null) input.setText(existingName)
        AlertDialog.Builder(act).setTitle(if (existingName == null) "Create playlist" else "Replace playlist songs")
            .setView(input).setNegativeButton("Cancel", null).setPositiveButton("Save to band") { _, _ ->
                val name = input.text.toString().trim()
                val selected = selectedBandSlots.toList()
                runWork("Saving playlist…", afterBand = true) {
                    // A listing read minutes ago here has each song's fingerprint already; the band checks it again before playing a member. Otherwise read fresh
                    // headers and prefixes in separate sessions: a prefix read leaves the export open.
                    val trusted = listFresh()
                    val entries = selected.withIndex().map { (i, n) ->
                        val listed = if (trusted) bandSlots?.firstOrNull { it.slot == n }?.takeIf { it.state == MusicBand.State.TRACK && it.track?.complete == true }?.fingerprint else null
                        if (listed != null) return@map listed
                        BandLink.use(act.applicationContext, timeoutMs = 3 * 60_000L, who = "Playlist song") { files ->
                            BandLink.reportProgress(i * 100 / selected.size)
                            val got = files.readPrefix(MusicTransfer.path(n), 4096) ?: throw MusicBand.ListingChanged("Song in slot ${n + 1} is no longer available. Refresh the band list.")
                            val parsed = MusicBand.parse(n, got.first, got.second)
                            val original = bandSlots?.firstOrNull { it.slot == n }
                            if (parsed.state != MusicBand.State.TRACK || parsed.track?.complete != true || original?.track == null ||
                                original.fileBytes != parsed.fileBytes || original.track.title != parsed.track.title || original.track.artist != parsed.track.artist || original.track.frames != parsed.track.frames || original.track.codec != parsed.track.codec)
                                throw MusicBand.ListingChanged("Song in slot ${n + 1} changed or is not playable. Refresh the band list.")
                            if (got.second > 4096) Thread.sleep(2300)
                            BandLink.reportProgress((i + 1) * 100 / selected.size)
                            MusicPlaylists.fingerprint(n, got.first)
                        }
                    }
                    BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Save playlist") { files ->
                        val old = playlists(files, 0, 30)
                        if (existingName == null && old.any { it.name.equals(name, true) }) throw BandFiles.BandException("A playlist with that name already exists.")
                        val updated = old.filterNot { it.name.equals(existingName, true) } + MusicPlaylists.ListEntry(name, entries)
                        writePlaylists(files, updated, 30)
                    }
                    act.runOnUiThread { selectedBandSlots.clear(); editingPlaylist = null; loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); renderPlaylists() }
                    "Saved playlist $name with ${entries.size} songs."
                }
            }.show()
    }

    private fun removeBandSelected() {
        val selected = selectedBandSlots.toList()
        if (selected.isEmpty()) return
        if (bandStale) { ui.setStatus(status, "Refresh the band songs before removing them.", true); return }
        val originals = bandSlots?.associateBy { it.slot } ?: return
        AlertDialog.Builder(act).setTitle("Remove from band?").setMessage("Remove ${selected.size} songs from the band? Phone copies stay in the library. Playlist references to removed songs are also removed.")
            .setNegativeButton("Cancel", null).setPositiveButton("Remove") { _, _ ->
                runWork("Removing band songs…", afterBand = true) {
                    var count = 0
                    try {
                        // One session for all songs, each handled in the order: its playlist references go, its header is read and compared with the listing
                        // (a changed song is left alone), then the 8-byte marker is written and read back. The check sits right before the overwrite.
                        BandLink.use(act.applicationContext, timeoutMs = (selected.size * 45_000L).coerceIn(60_000L, 60 * 60_000L), who = "Remove band songs") { files ->
                            for ((i, n) in selected.withIndex()) {
                                fun at(part: Int) = (i * 2 + part) * 100 / (selected.size * 2)
                                BandLink.reportProgress(at(0))
                                invalidateSlot(files, n, at(0), at(1))
                                MusicBand.clear(files, n) { current ->
                                    val original = originals[n]
                                    val a = current.track; val b = original?.track
                                    if (current.state != MusicBand.State.TRACK || a == null || b == null || current.fileBytes != original.fileBytes ||
                                        a.title != b.title || a.artist != b.artist || a.codec != b.codec || a.frames != b.frames || a.complete != b.complete)
                                        throw MusicBand.ListingChanged("Song in slot ${n + 1} changed. Refresh the band list.")
                                }
                                BandLink.reportProgress(at(2))
                                count++
                                act.runOnUiThread { selectedBandSlots.remove(n) }
                            }
                        }
                        bandStale = true; saveBand()
                        "Removed $count songs from the band. Refresh the list."
                    } catch (e: Exception) { bandStale = true; saveBand(); noteDesync(e, any = true); "Removed $count of ${selected.size}; ${e.message}. Refresh the band list." }
                }
            }.show()
    }

    /** One band session per call: [MusicBand.list] starts a new one after each file whose header it read. */
    private fun bandSessions(): (work: (BandFiles) -> Unit) -> Unit = { work ->
        BandLink.use(act.applicationContext, timeoutMs = 3 * 60_000L, who = "Music slots") { files -> work(files) }
    }

    private fun refreshBand() {
        runWork("Reading the band's music slots…", afterBand = true) {
            val list = MusicBand.list(bandSessions(), onSlot = { n -> BandLink.reportProgress(n * 100 / MusicTransfer.SLOTS); act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) ui.setStatus(status, "Reading the band's music slots… $n") } })
            setBand(list)
            DesyncStore.clear(act.applicationContext, BandSection.MUSIC)      // a full read of every slot has replaced the copy
            act.runOnUiThread { selectedBandSlots.clear(); editingPlaylist = null }
            "Read ${list.count { it.state == MusicBand.State.TRACK }} songs from the band."
        }
    }

    private fun addClicked() {
        if (importing) { stopImport.set(true); add.text = "Stopping…"; ui.enable(add, false); return }
        if (working) return
        AlertDialog.Builder(act).setTitle("Add MP3").setItems(arrayOf("Choose files", "Choose a folder")) { _, which -> if (which == 0) pickFiles() else pickFolder() }.show()
    }

    private fun pickFiles() {
        try {
            act.startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                addCategory(Intent.CATEGORY_OPENABLE); type = "audio/*"; putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
            }, PICK)
        } catch (_: Exception) { ui.setStatus(status, "Could not open the file picker.", true) }
    }

    private fun pickFolder() {
        try { act.startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_FOLDER) }
        catch (_: Exception) { ui.setStatus(status, "Could not open the folder picker.", true) }
    }

    fun onPicked(uris: List<Uri>) {
        if (uris.isEmpty()) return
        startImport { uris.map { it to MusicFolder.displayName(act, it) } }
    }

    fun onFolderPicked(tree: Uri) = startImport { MusicFolder.mp3s(act, tree) }

    /** Converts the files one after another on the worker; one failing file does not stop the rest. Progress goes to the status line and, through [MusicImportJob], to the top bar. */
    private fun startImport(source: () -> List<Pair<Uri, String>>) {
        if (working) return
        val chosen = codec
        working = true; importing = true; stopImport.set(false)
        add.text = "Stop import"; ui.enable(add, true); ui.setStatus(status, "Looking for MP3 files…"); render()
        fun onUi(block: () -> Unit) = act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) block() }
        fun done(message: String, error: Boolean) = onUi {
            importing = false; working = false; add.text = "Add MP3"; ui.enable(add, true); ui.setStatus(status, message, error); render()
        }
        try {
            Execution.worker.execute {
                var added = 0; val failed = ArrayList<String>(); var total = 0
                val message = try {
                    val files = source(); total = files.size
                    if (files.isEmpty()) "No MP3 files found." else {
                        for ((i, f) in files.withIndex()) {
                            if (stopImport.get()) break
                            MusicImportJob.update(total, i, f.second, 0)
                            onUi { ui.setStatus(status, "Converting ${i + 1} of $total: ${f.second}") }
                            try { library.importMp3(f.first, chosen) { p -> MusicImportJob.update(total, i, f.second, p) }; added++; onUi { render() } }
                            catch (e: Exception) { failed += "${f.second}: ${e.message ?: "failed"}" }
                        }
                        buildString {
                            append(if (stopImport.get()) "Stopped. Added $added of $total songs." else "Added $added of $total songs.")
                            if (failed.isNotEmpty()) append(" Failed: ").append(failed.take(3).joinToString("; ")).append(if (failed.size > 3) "; and ${failed.size - 3} more." else "")
                        }
                    }
                } catch (e: Exception) { e.message ?: "Import failed." } finally { MusicImportJob.finish() }
                done(message, failed.isNotEmpty() && added == 0 || message == "Import failed.")
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) { done("Another task is running. Try again.", true) }
    }

    private fun render() {
        if (!::results.isInitialized) return
        results.removeAllViews()
        val actions = libraryActions
        fun updateActions() {
            actions.removeAllViews()
            actions.visibility = if (page == 0 && (selectedTracks.isNotEmpty() || sendingQueue)) View.VISIBLE else View.GONE
            if (selectedTracks.isEmpty() && !sendingQueue) return
            val sendSelected = if (sendingQueue) musicPrimary("Stop sending") {
                stopQueue.set(true)
                ui.setStatus(status, "Stopping after the current song…")
                render(); setQueueControlsEnabled(false)
            } else musicPrimary("Send to band (${selectedTracks.size})") {
                val byId = library.list().associateBy { it.id }; val queue = selectedTracks.mapNotNull { byId[it] }
                if (queue.isNotEmpty()) confirmQueue(queue)
            }
            val remove = ui.secondary("Remove (${selectedTracks.size})") { removeSelected() }
            val clear = ui.secondary("Clear") { selectedTracks.clear(); render() }
            ui.enable(sendSelected, if (sendingQueue) !stopQueue.get() else !working)
            listOf(remove, clear).forEach { ui.enable(it, !working) }
            actions.addView(ui.row(sendSelected, remove, clear, gravity = Gravity.START))
        }
        updateActions()
        val query = if (::search.isInitialized) search.text.toString().trim().lowercase(Locale.ROOT) else ""
        val tracks = runCatching { library.list() }.getOrElse {
            results.addView(ui.muted("Could not open the library: ${it.message}")); return
        }.filter { it.title.lowercase(Locale.ROOT).contains(query) || it.artist.lowercase(Locale.ROOT).contains(query) }
        val all = if (!libraryArtists) musicPrimary("All songs") { libraryArtists = false; chosenArtist = null; render() } else ui.secondary("All songs") { libraryArtists = false; chosenArtist = null; render() }
        val artists = if (libraryArtists) musicPrimary("Artists") { libraryArtists = true; chosenArtist = null; render() } else ui.secondary("Artists") { libraryArtists = true; chosenArtist = null; render() }
        ui.enable(all, !working); ui.enable(artists, !working)
        results.addView(ui.row(all, artists, gravity = Gravity.START))
        chosenArtist?.let { results.addView(artistBack(it)) }
        if (tracks.isEmpty()) { results.addView(ui.muted(if (query.isEmpty()) "No tracks yet. Add an MP3 to get started." else "No matching songs or artists.")); return }
        if (libraryArtists && chosenArtist == null) {
            tracks.groupBy { it.artist.ifBlank { "Unknown artist" } }.entries.sortedWith(compareBy({ it.key.lowercase(Locale.ROOT) }, { it.key })).forEach { (artist, songs) ->
                results.addView(artistRow(artist, songs.size))
                results.addView(View(act).apply { setBackgroundColor(0xFF3C3C3C.toInt()) }, LinearLayout.LayoutParams(-1, ui.dp(1)))
            }
            return
        }
        if (chosenArtist != null && tracks.none { it.artist.ifBlank { "Unknown artist" } == chosenArtist }) {
            results.addView(ui.muted("No matching songs for this artist."))
        }
        tracks.filter { chosenArtist == null || it.artist.ifBlank { "Unknown artist" } == chosenArtist }.groupBy { it.artist.ifBlank { "Unknown artist" } }.forEach { (artist, songs) ->
            if (chosenArtist == null) results.addView(artistHeading(artist))
            songs.forEach { track ->
                val onBand = !bandStale && !DesyncStore.isFlagged(act.applicationContext, BandSection.MUSIC) && runCatching {
                    val fp = MusicPlaylists.fingerprint(0, filePrefix(track.file))
                    bandSlots?.any { slot -> slot.state == MusicBand.State.TRACK && slot.track?.complete == true && slot.fileBytes == track.file.length() && slot.fingerprint?.let { it.hash1 == fp.hash1 && it.hash2 == fp.hash2 } == true } == true
                }.getOrDefault(false)
                results.addView(songRow(track.title, "$artist · ${track.codec.label} · ${BandSpace.size(track.bytes)}", track.id in selectedTracks, track, onBand) {
                    if (!selectedTracks.add(track.id)) selectedTracks.remove(track.id)
                    updateActions(); track.id in selectedTracks
                })
            }
        }
        updateActions()
    }

    private fun removeSelected() {
        val byId = library.list().associateBy { it.id }
        val tracks = selectedTracks.mapNotNull { byId[it] }
        if (tracks.isEmpty()) return
        AlertDialog.Builder(act).setTitle("Remove from phone?")
            .setMessage("Remove ${tracks.size} selected songs from this phone's music library? Songs already on the band are not changed.")
            .setNegativeButton("Cancel", null).setPositiveButton("Remove") { _, _ ->
                if (tracks.any { it.id == preview.playingId }) preview.stop()
                var count = 0
                try {
                    for (track in tracks) { library.remove(track); selectedTracks.remove(track.id); count++ }
                    ui.setStatus(status, "Removed $count songs from the phone.")
                } catch (e: Exception) { ui.setStatus(status, "Removed $count of ${tracks.size}; ${e.message}", true) }
                render()
            }.show()
    }

    private fun chooseDevice(addr: String, name: String?): Boolean {
        if (working) {
            ui.setStatus(deviceStatus, "Wait for the current Music task to finish, then select the earphones again.", true)
            return false
        }
        working = true; ui.enable(add, false); render()
        ui.setStatus(deviceStatus, "Saving earphones to the band…")
        try {
            Execution.worker.execute {
                val result = runCatching { MusicTransfer.saveAddress(act.applicationContext, addr) }
                act.runOnUiThread {
                    if (act.isDestroyed || act.isFinishing) return@runOnUiThread
                    working = false; ui.enable(add, true); render()
                    result.onSuccess { ui.setStatus(deviceStatus, "Earphones saved on the band.") }
                        .onFailure { ui.setStatus(deviceStatus, "Saved on phone, but not confirmed on band: ${it.message ?: "connection failed"}. Select again to retry.", true) }
                }
            }
            preferences.edit().putString("headphone_address", addr).putString("headphone_name", name ?: "").apply()
            if (::address.isInitialized) address.setText(addr)
            renderSelected()
        } catch (_: java.util.concurrent.RejectedExecutionException) {
            working = false; ui.enable(add, true); render()
            ui.setStatus(deviceStatus, "Another task is running. Select the earphones again when it finishes.", true)
            return false
        }
        return true
    }

    private fun renderSelected() {
        val saved = preferences.getString("headphone_address", "")
        val label = PairedDevices.selectedLabel(saved, preferences.getString("headphone_name", ""))
        selectedText.text = if (PairedDevices.normalize(saved ?: "") == null) label else "Selected: $label"
    }

    private fun adapter(): BluetoothAdapter? = (act.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager)?.adapter

    private fun has(permission: String) = Build.VERSION.SDK_INT < 31 || act.checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED

    /** Android 12+: BLUETOOTH_CONNECT for names and paired devices, BLUETOOTH_SCAN to discover. Before 12: location for discovery. */
    private fun ensurePermissions(scan: Boolean): Boolean {
        val needed = mutableListOf<String>()
        if (Build.VERSION.SDK_INT >= 31) {
            if (!has(Manifest.permission.BLUETOOTH_CONNECT)) needed += Manifest.permission.BLUETOOTH_CONNECT
            if (scan && !has(Manifest.permission.BLUETOOTH_SCAN)) needed += Manifest.permission.BLUETOOTH_SCAN
        } else if (scan && act.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) {
            needed += Manifest.permission.ACCESS_FINE_LOCATION
        }
        if (needed.isEmpty()) return true
        pendingScan = scan
        act.requestPermissions(needed.toTypedArray(), BT_PERMISSION)
        ui.setStatus(deviceStatus, "Allow nearby devices when asked, then the list appears.")
        return false
    }

    fun onPermissionResult(requestCode: Int) {
        if (requestCode != BT_PERMISSION) return
        val scan = pendingScan
        if (ensureGranted(scan)) { if (scan) scanNearby() else showPaired() }
        else ui.setStatus(deviceStatus, "Bluetooth permission was refused. Allow Nearby devices for this app in the phone's app settings, or use Enter address.", true)
    }

    private fun ensureGranted(scan: Boolean): Boolean =
        if (Build.VERSION.SDK_INT >= 31) has(Manifest.permission.BLUETOOTH_CONNECT) && (!scan || has(Manifest.permission.BLUETOOTH_SCAN))
        else !scan || act.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED

    private fun readyAdapter(scan: Boolean): BluetoothAdapter? {
        val a = adapter()
        if (a == null) { ui.setStatus(deviceStatus, "This phone has no Bluetooth. Use Enter address.", true); return null }
        if (!ensurePermissions(scan)) return null
        if (!a.isEnabled) { ui.setStatus(deviceStatus, "Bluetooth is off. Turn it on, then try again.", true); return null }
        return a
    }

    private fun toBt(d: BluetoothDevice, name: String? = null, cls: Int? = null): BtDevice =
        BtDevice(name ?: runCatching { d.name }.getOrNull(), d.address, cls ?: runCatching { d.bluetoothClass?.deviceClass }.getOrNull())

    private fun showPaired() {
        stopScan()
        val a = readyAdapter(false) ?: return
        val bonded = try { a.bondedDevices.map { toBt(it) } } catch (e: SecurityException) {
            ui.setStatus(deviceStatus, "Bluetooth permission is missing. Allow Nearby devices for this app, or use Enter address.", true); return
        }
        found = bonded.toMutableList(); listMode = 1
        renderDevices()
    }

    private fun scanNearby() {
        if (scanning) { stopScan(); renderDevices(); return }
        val a = readyAdapter(true) ?: return
        found = mutableListOf(); listMode = 2
        val r = object : BroadcastReceiver() {
            override fun onReceive(c: Context, i: Intent) {
                when (i.action) {
                    BluetoothDevice.ACTION_FOUND -> {
                        @Suppress("DEPRECATION") val d = if (Build.VERSION.SDK_INT >= 33) i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java) else i.getParcelableExtra<BluetoothDevice>(BluetoothDevice.EXTRA_DEVICE)
                        @Suppress("DEPRECATION") val cls = if (Build.VERSION.SDK_INT >= 33) i.getParcelableExtra(BluetoothDevice.EXTRA_CLASS, BluetoothClass::class.java) else i.getParcelableExtra<BluetoothClass>(BluetoothDevice.EXTRA_CLASS)
                        if (d != null) {
                            val item = toBt(d, i.getStringExtra(BluetoothDevice.EXTRA_NAME), cls?.deviceClass)
                            found.removeAll { it.address.equals(item.address, true) }
                            found.add(item); renderDevices()
                        }
                    }
                    BluetoothAdapter.ACTION_DISCOVERY_FINISHED -> { stopScan(); renderDevices() }
                }
            }
        }
        val filter = IntentFilter().apply { addAction(BluetoothDevice.ACTION_FOUND); addAction(BluetoothAdapter.ACTION_DISCOVERY_FINISHED) }
        try {
            if (Build.VERSION.SDK_INT >= 33) act.registerReceiver(r, filter, Context.RECEIVER_EXPORTED) else act.registerReceiver(r, filter)
            receiver = r
            if (!a.startDiscovery()) { stopScan(); ui.setStatus(deviceStatus, "Could not start the scan. Try again.", true); return }
        } catch (e: SecurityException) {
            stopScan(); ui.setStatus(deviceStatus, "Bluetooth permission is missing. Allow Nearby devices for this app, or use Enter address.", true); return
        }
        scanning = true; scanButton.text = "Stop scanning"
        renderDevices()
    }

    /** Ends discovery and the receiver; also called from the Activity's onStop. */
    fun stop() { stopScan(); preview.stop(); if (::results.isInitialized) render() }

    private fun stopScan() {
        receiver?.let { runCatching { act.unregisterReceiver(it) } }; receiver = null
        if (scanning) runCatching { adapter()?.cancelDiscovery() }
        scanning = false
        if (::scanButton.isInitialized) scanButton.text = "Scan for new devices"
    }

    private fun renderDevices() {
        deviceList.removeAllViews()
        if (listMode == 0) return
        val rows = PairedDevices.rows(found, showAll, preferences.getString("headphone_address", ""))
        val title = if (listMode == 1) "Paired devices" else if (scanning) "Searching nearby… (put the earphones in pairing mode)" else "Nearby devices"
        ui.setStatus(deviceStatus, title)
        if (rows.isEmpty()) deviceList.addView(ui.muted(
            if (listMode == 1) "No paired headphones found. Pair them in Bluetooth settings, or show all paired devices." else if (scanning) "Nothing found yet…" else "No nearby headphones found. Check that they are in pairing mode."))
        rows.forEach { row ->
            val label = row.title + if (row.selected) "  ✓" else ""
            deviceList.addView(ui.secondary(label) {
                if (!working) { stopScan(); listMode = 0; renderDevices() }
                chooseDevice(row.address, row.title)
            })
        }
        deviceList.addView(ui.secondary(if (showAll) "Show headphones only" else "Show all devices") { showAll = !showAll; renderDevices() })
        if (listMode == 2 && !scanning) deviceList.addView(ui.muted("Found it but cannot connect? Pair it first in Bluetooth settings, then choose it from the paired devices."))
    }

    private fun confirmQueue(tracks: List<MusicTrack>) {
        if (working) return
        val value = PairedDevices.normalize(preferences.getString("headphone_address", "") ?: "")
        if (value == null) { ui.setStatus(status, "Choose your earphones before sending.", true); return }
        if (Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); ui.setStatus(status, "Allow nearby devices, then send again."); return
        }
        AlertDialog.Builder(act).setTitle("Send ${tracks.size} songs?")
            .setMessage("The band's latest free-space reading is checked first, and nothing is sent if the selection does not fit. Songs are sent one after another to free slots. A failure stops the queue; unsent songs stay selected.")
            .setNegativeButton("Cancel", null).setPositiveButton("Send") { _, _ ->
                stopQueue.set(false); sendingQueue = true; preview.stop()
                setQueueControlsEnabled(false)
                runWork("Checking band space…", afterBand = true, onFinish = {
                    sendingQueue = false; setQueueControlsEnabled(true); renderPlaylists()
                }) {
                    var done = 0
                    try {
                        val free = BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Music space") { files ->
                            val space = BandSpace.parse(files.read(BandSpace.PATH, BandSpace.MAX))
                            if (space != null) BandStorageStore.saveSpace(act.applicationContext, space, System.currentTimeMillis())
                            when (space?.part) { 0 -> space.nand?.free; 1 -> space.user?.free; else -> null }
                                ?: throw BandFiles.WriteNotStarted("No valid storage reading on the band yet. Open Music on the band, wait a minute, then try again (or use Storage > Read total only).")
                        }
                        if (stopQueue.get()) throw java.util.concurrent.CancellationException()
                        val required = tracks.sumOf { it.file.length() } + MusicTransfer.RESERVE_BYTES + MusicTransfer.ADDRESS_BYTES
                        if (free < required) throw BandFiles.WriteNotStarted("Not enough space for the selection according to the band's latest reading (it can be a few minutes old): ${BandSpace.size(free)} free; ${BandSpace.size(required)} required including reserve. Remove songs from the selection or free space on the band.")
                        // One listing for the whole queue. After each song the list is updated from the file just sent (it was read back byte for byte), and the
                        // destination is checked on the band right before it is written ([MusicTransfer.send] expectEmpty), so the next song needs no new listing.
                        val read = MusicBand.list(bandSessions(), onSlot = { _ -> if (stopQueue.get()) throw java.util.concurrent.CancellationException() })
                        bandAt = System.currentTimeMillis()
                        var list = read
                        bandSlots = list; bandStale = false; saveBand()
                        val totalBytes = tracks.sumOf { it.file.length() }
                        if (totalBytes <= 0L) throw BandFiles.WriteNotStarted("The selected music files are empty.")
                        var completedBytes = 0L
                        for ((i, track) in tracks.withIndex()) {
                            if (stopQueue.get()) break
                            val dest = MusicBand.firstFree(list) ?: throw BandFiles.WriteNotStarted("All music slots are in use.")
                            val base = (completedBytes * 100 / totalBytes).toInt()
                            MusicTransfer.send(act.applicationContext, track.file, dest, value, expectEmpty = true, checkSpace = false, before = { files -> invalidateSlot(files, dest, base, base) }) { percent ->
                                BandLink.reportProgress(MusicTransfer.queuePercent(completedBytes, track.file.length(), totalBytes, percent))
                                act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing && !stopQueue.get()) ui.setStatus(status, "Sending ${i + 1} of ${tracks.size}… $percent%") }
                            }
                            done++
                            completedBytes += track.file.length()
                            list = MusicBand.withSlot(list, MusicBand.sentSlot(dest, filePrefix(track.file), track.file.length()))
                            bandSlots = list; bandStale = false; saveBand()
                            act.runOnUiThread { selectedTracks.remove(track.id) }
                        }
                        bandSlots = list; bandStale = false; saveBand()      // [bandAt] is the time of the listing above; the new songs are verified by their read-back, not listed again
                        if (stopQueue.get()) "Stopped. Sent and verified $done of ${tracks.size} songs." else "Sent and verified $done songs."
                    } catch (_: java.util.concurrent.CancellationException) { "Stopped. Sent and verified $done of ${tracks.size} songs." }
                    catch (e: Exception) { bandStale = true; saveBand(); noteDesync(e, any = true); "Sent $done of ${tracks.size}; ${e.message}" }
                }
            }.show()
    }

    /** The first bytes of a song file as the band's listing reads them (the header and the playlist fingerprint's span). */
    private fun filePrefix(file: java.io.File): ByteArray {
        val bytes = ByteArray(minOf(MusicBand.FINGERPRINT_BYTES.toLong(), file.length()).toInt())
        file.inputStream().use { java.io.DataInputStream(it).readFully(bytes) }
        return bytes
    }

    /** Disable the Music page controls while preserving the action bar's Stop button. */
    private fun setQueueControlsEnabled(enabled: Boolean) {
        fun setTree(view: View) {
            if (enabled) {
                queueControlStates.remove(view)?.let { view.isEnabled = it }
            } else {
                if (!queueControlStates.containsKey(view)) queueControlStates[view] = view.isEnabled
                view.isEnabled = false
            }
            if (view is ViewGroup) for (i in 0 until view.childCount) setTree(view.getChildAt(i))
        }
        setTree(pageContainer)
        setTree(nav)
        setTree(bandActions)
        if (enabled) queueControlStates.clear()
    }

    private fun runWork(message: String, afterBand: Boolean = false, onSuccess: (() -> Unit)? = null, onFinish: (() -> Unit)? = null, work: () -> String) {
        if (working) return
        working = true; ui.enable(add, false); ui.setStatus(status, message); render()
        if (sendingQueue) setQueueControlsEnabled(false)
        try {
            Execution.worker.execute {
                val result = runCatching(work)
                act.runOnUiThread {
                    if (act.isDestroyed || act.isFinishing) return@runOnUiThread
                    working = false; ui.enable(add, true); loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); onFinish?.invoke()
                    result.onSuccess { ui.setStatus(status, it) }.onFailure { noteDesync(it); ui.setStatus(status, it.message ?: "Music operation failed.", true) }
                    render(); if (afterBand) renderBand()
                    if (result.isSuccess) onSuccess?.invoke()
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) {
            working = false; ui.enable(add, true); loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); onFinish?.invoke(); ui.setStatus(status, "Another task is running. Try again.", true); render()
        }
    }
}
