package dev.fit3.home

import android.Manifest
import android.app.Activity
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

/** Music library, sends and the band listing. */
class MusicTab(private val act: Activity, private val ui: Ui) {
    companion object { const val PICK = 43; const val PICK_FOLDER = 45; const val AUTO_SLOT = "First free slot (automatic)" }
    private val library = MusicLibrary(act.applicationContext)
    private val preview = MusicPreview { _, error ->
        if (!act.isDestroyed && !act.isFinishing) {
            if (error != null) ui.toast(error, true)
            render()
        }
    }
    private val preferences = act.getSharedPreferences("music_ui", Activity.MODE_PRIVATE)
    private lateinit var results: LinearLayout
    private lateinit var status: TextView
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
    private var migrateBanner: View? = null
    private var migrateDot: View? = null
    private lateinit var nav: LinearLayout
    private lateinit var libraryActions: LinearLayout
    private lateinit var bandActions: LinearLayout
    private lateinit var libraryCard: View
    private lateinit var bandCard: View
    private lateinit var bandTotal: TextView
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
    private fun snapshot() = bandSlots?.let { MusicBandCache.Snapshot(it, bandAt, bandStale) }
    private fun take(s: MusicBandCache.Snapshot) { bandSlots = s.slots; bandAt = s.at; bandStale = s.stale }
    /** After a read of the band. A list kept in doubt ([MusicBandCache.adopt]) counts as tried, so page switches do not read the band again. */
    private fun setBand(list: List<MusicBand.Slot>) {
        val s = MusicBandCache.adopt(snapshot(), list, System.currentTimeMillis(), BandMigration.notice(act.applicationContext, BandMigration.MUSIC.app))
        take(s); autoTried = s.stale; saveBand()
    }
    /** The quiet refresh on opening "On the band" was tried since the last read ([MusicBandCache.refreshOnOpen]). */
    @Volatile private var autoTried = false
    private val selectedTracks = linkedSetOf<String>()
    private val selectedBandSlots = linkedSetOf<Int>()
    private var libraryArtists = false
    private var chosenArtist: String? = null
    private var bandArtists = false
    private var playlistArtists = false
    private var chosenPlaylistArtist: String? = null
    private lateinit var playlistSongs: LinearLayout
    private lateinit var playlistSearch: EditText
    private var chosenBandArtist: String? = null
    private var editingPlaylist: String? = null
    private var codec = MusicCodec.values().firstOrNull { it.name == preferences.getString("codecName", null) } ?: MusicCodec.OPUS_96

    fun build(): View {
        // Keep the section switcher visible while the selected section scrolls.
        val root = ui.column()
        val header = ui.column().apply { setPadding(ui.dp(22), ui.dp(18), ui.dp(22), 0) }
        header.addView(ui.eyebrow("FIT3 COMPANION"))
        migrateDot = BandMigration.dot(act, ui).apply { visibility = View.GONE; (layoutParams as LinearLayout.LayoutParams).marginStart = ui.dp(10) }
        header.addView(LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = android.view.Gravity.CENTER_VERTICAL
            addView(ui.text("Music", 27f, bold = true).apply { setPadding(0, ui.dp(8), 0, ui.dp(2)) }); addView(migrateDot)
        })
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
        val banner = BandMigration.banner(act, ui, BandMigration.MUSIC.app)
        migrateBanner = banner
        Banner.insert(ui, pageContainer, banner)
        add = ui.primary("Add MP3") { addClicked() }
        search = ui.input("Search songs or artists").apply {
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) { render() }
                override fun afterTextChanged(s: Editable?) {}
            })
        }
        results = ui.column()
        val codecChoice = ui.selector("Convert new tracks to", MusicCodec.values().map { it.pickerLabel }, { codec.ordinal }) {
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
        val fullRead = ui.secondary("Full slot read (slow, diagnostic)") { fullSlotRead() }
        bandSearch = ui.input("Search songs or artists").apply {
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) { renderBand() }
                override fun afterTextChanged(s: Editable?) {}
            })
        }
        bandTotal = ui.muted("").apply { gravity = Gravity.END; setPadding(0, 0, 0, ui.dp(6)) }
        val bandHeader = LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
            addView(ui.heading("On the band"), LinearLayout.LayoutParams(0, -2, 1f))
            addView(bandTotal, LinearLayout.LayoutParams(-2, -2).apply { marginStart = ui.dp(8) })
        }
        bandCard = ui.card(bandHeader, ui.muted("Music currently on your band."), DesyncChip(act, ui, setOf(BandSection.MUSIC, BandSection.PLAYLISTS)).view, refresh, bandSearch, bandList, fullRead)
        pageContainer.addView(bandCard)
        playlistList = ui.column()
        playlistSongs = ui.column()
        playlistSearch = ui.input("Search songs or artists").apply {
            visibility = View.GONE
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) { renderPlaylists() }
                override fun afterTextChanged(s: Editable?) {}
            })
        }
        playlistCard = ui.card(ui.heading("Playlists"), ui.muted("Manage playlists and their songs. Cached on this phone; refresh to check the band."), DesyncChip(act, ui, setOf(BandSection.PLAYLISTS)).view, playlistList, playlistSearch, playlistSongs)
        pageContainer.addView(playlistCard)

        root.addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
            override fun onViewAttachedToWindow(v: View) { BandDataCheckJob.listeners.add(checkListener) }
            override fun onViewDetachedFromWindow(v: View) { BandDataCheckJob.listeners.remove(checkListener) }
        })
        header.addView(nav)
        renderBand(); renderPlaylists(); render(); selectPage(0)
        return root
    }

    private fun musicPrimary(label: String, action: () -> Unit): Button = ui.primary(label, action)

    private fun selectPage(which: Int) {
        page = which
        libraryCard.visibility = if (which == 0) View.VISIBLE else View.GONE
        bandCard.visibility = if (which == 1) View.VISIBLE else View.GONE
        playlistCard.visibility = if (which == 2) View.VISIBLE else View.GONE
        libraryActions.visibility = if (which == 0 && selectedTracks.isNotEmpty()) View.VISIBLE else View.GONE
        bandActions.visibility = if (which == 1 && selectedBandSlots.isNotEmpty()) View.VISIBLE else View.GONE
        // Opening "On the band" with no listing, or one in doubt (stale or flagged), reads the band's scan by itself; a confirmed listing is shown as is.
        if (which == 1 && !working && MusicBandCache.refreshOnOpen(bandSlots?.let { MusicBandCache.Snapshot(it, bandAt, bandStale) },
                DesyncStore.isFlagged(act.applicationContext, BandSection.MUSIC), autoTried)) refreshBand(quiet = true)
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

    private fun songRow(title: String, subtitle: String, selected: Boolean, previewTrack: MusicTrack? = null, onBand: MusicBandCache.Mark = MusicBandCache.Mark.NONE, toggle: () -> Boolean): View {
        val mark = SelectionMark(selected)
        val bandText = when (onBand) { MusicBandCache.Mark.ON_BAND -> ", on the band"; MusicBandCache.Mark.LAST_KNOWN -> ", on the band at the last read"; MusicBandCache.Mark.NONE -> "" }
        val row = LinearLayout(act).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; minimumHeight = ui.dp(55)
            addView(mark, LinearLayout.LayoutParams(ui.dp(38), ui.dp(44)))
            addView(ui.column().apply {
                addView(ScrollingLine(ui.text(title, 15f, bold = true).apply {
                    if (onBand != MusicBandCache.Mark.NONE) {
                        val icon = act.getDrawable(R.drawable.ic_music_on_band)!!.mutate()
                        icon.alpha = if (onBand == MusicBandCache.Mark.LAST_KNOWN) 90 else 255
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
            contentDescription = "$title, $subtitle$bandText, ${if (selected) "selected" else "not selected"}"
            setOnClickListener {
                if (!working) { val value = toggle(); mark.checked = value; mark.invalidate(); contentDescription = "$title, $subtitle$bandText, ${if (value) "selected" else "not selected"}" }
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
            any && e is BandFiles.BandException && e !is LinkException && e !is BandFiles.WriteNotStarted && e !is MusicMessages.UserError -> DesyncStore.flag(ctx, BandSection.MUSIC, "a band operation stopped part-way: ${e.message}")
        }
    }
    private class PlaylistChanged(message: String) : MusicMessages.UserError(message)

    private fun renderBand() {
        syncCaches()
        if (!::bandList.isInitialized) return
        bandList.removeAllViews()
        bandTotal.text = bandSlots?.let { sl ->
            "Music on the band: " + MusicBand.shortTotal(sl.sumOf { if (it.state == MusicBand.State.TRACK) it.track?.durationMs ?: 0L else 0L })
        } ?: ""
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
        if (slots == null) { bandList.addView(ui.muted(if (working) "Reading the songs on the band…" else "Refresh to see the songs on the band.")); return }
        val readTime = java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM, java.text.DateFormat.SHORT).format(java.util.Date(bandAt))
        bandList.addView(ui.muted("Last read $readTime" + if (bandStale) " · Songs may have changed; the band is checked again before any change." else ""))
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
            bandList.addView(songRow(t.title, "$artist · ${MusicBand.clock(t.durationMs)}" + MusicBand.codecLabel(s).let { if (it.isEmpty()) "" else " · $it" } + (if (s.fileBytes > 0) " · ${BandSpace.size(s.fileBytes)}" else ""), s.slot in selectedBandSlots) {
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
        playlistList.removeAllViews(); playlistSongs.removeAllViews(); playlistSearch.visibility = View.GONE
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
            fun total(l: MusicPlaylists.ListEntry) = MusicBand.shortTotal(l.songs.sumOf { e -> bandSlots?.firstOrNull { it.slot == e.slot }?.track?.durationMs ?: 0L })
            val nameView = TextView(act).apply {
                textSize = 15f; setTextColor(ui.color(R.color.text)); text = selected.name
                setSingleLine(true); ellipsize = android.text.TextUtils.TruncateAt.MARQUEE; marqueeRepeatLimit = -1; isSelected = true
            }
            val totalView = TextView(act).apply {
                textSize = 15f; setTextColor(ui.color(R.color.text_secondary)); text = total(selected); setSingleLine(true); gravity = Gravity.END
            }
            val arrow = TextView(act).apply { textSize = 15f; setTextColor(ui.color(R.color.text)); text = "▾" }
            playlistList.addView(ui.heading("Choose playlist").apply { setPadding(0, ui.dp(12), 0, 0) })
            playlistList.addView(LinearLayout(act).apply {
                orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
                setBackgroundResource(R.drawable.bg_select); setPadding(ui.dp(15), 0, ui.dp(15), 0)
                layoutParams = LinearLayout.LayoutParams(-1, ui.dp(50)).apply { topMargin = ui.dp(8) }
                addView(nameView, LinearLayout.LayoutParams(0, -2, 1f))
                addView(totalView, LinearLayout.LayoutParams(-2, -2).apply { marginStart = ui.dp(10) })
                addView(arrow, LinearLayout.LayoutParams(-2, -2).apply { marginStart = ui.dp(8) })
                setOnClickListener {
                    AppDialog.Builder(act).setTitle("Choose playlist").setSingleChoiceItems(lists.map { "${it.name}  ·  ${total(it)}" }.toTypedArray(), index) { d, which ->
                        currentPlaylist = lists[which].name; removedPlaylistSlots.clear(); renderPlaylists(); d.dismiss()
                    }.setNegativeButton(R.string.cancel, null).show()
                }
            })
            val save = musicPrimary("Remove selected") { savePlaylistChanges(selected) }
            val edit = ui.secondary("Add songs") { editPlaylist(selected) }
            val delete = ui.secondary("Delete") { deletePlaylist(selected.name) }
            listOf(save, edit, delete).forEach { ui.enable(it, !working) }
            playlistList.addView(ui.row(save, edit, delete, gravity = Gravity.START))
            playlistSearch.visibility = View.VISIBLE
            val query = playlistSearch.text.toString().trim().lowercase(Locale.ROOT)
            fun trackOf(e: MusicPlaylists.Entry) = bandSlots?.firstOrNull { it.slot == e.slot }?.track
            fun artistOf(e: MusicPlaylists.Entry) = (trackOf(e)?.artist ?: "").ifBlank { "Unknown artist" }
            val songs = selected.songs.filter { e -> val t = trackOf(e); query.isEmpty() || (t != null && (t.title.lowercase(Locale.ROOT).contains(query) || t.artist.lowercase(Locale.ROOT).contains(query))) }
            val all = if (!playlistArtists) musicPrimary("All songs") { playlistArtists = false; chosenPlaylistArtist = null; renderPlaylists() } else ui.secondary("All songs") { playlistArtists = false; chosenPlaylistArtist = null; renderPlaylists() }
            val artists = if (playlistArtists) musicPrimary("Artists") { playlistArtists = true; chosenPlaylistArtist = null; renderPlaylists() } else ui.secondary("Artists") { playlistArtists = true; chosenPlaylistArtist = null; renderPlaylists() }
            ui.enable(all, !working); ui.enable(artists, !working)
            playlistSongs.addView(ui.row(all, artists, gravity = Gravity.START))
            chosenPlaylistArtist?.let { artist -> playlistSongs.addView(artistBack(artist) { chosenPlaylistArtist = null; renderPlaylists() }) }
            if (songs.isEmpty()) { playlistSongs.addView(ui.muted(if (selected.songs.isEmpty()) "No songs in this playlist." else "No matching songs or artists.")); return }
            if (playlistArtists && chosenPlaylistArtist == null) {
                songs.groupBy { artistOf(it) }.entries.sortedWith(compareBy({ it.key.lowercase(Locale.ROOT) }, { it.key })).forEach { (artist, es) ->
                    playlistSongs.addView(artistRow(artist, es.size) { chosenPlaylistArtist = artist; renderPlaylists() })
                    playlistSongs.addView(View(act).apply { setBackgroundColor(0xFF3C3C3C.toInt()) }, LinearLayout.LayoutParams(-1, ui.dp(1)))
                }
                return
            }
            songs.filter { chosenPlaylistArtist == null || artistOf(it) == chosenPlaylistArtist }.groupBy { artistOf(it) }.forEach { (group, es) ->
                if (chosenPlaylistArtist == null) playlistSongs.addView(artistHeading(group))
                es.forEach { entry ->
                    val track = trackOf(entry)
                    val title = track?.title ?: "Song in slot ${entry.slot + 1}"
                    val subtitle = track?.let { "${it.artist.ifBlank { "Unknown artist" }} · ${MusicBand.clock(it.durationMs)}" } ?: "Refresh band songs to see details"
                    // Selected = marked for removal; nothing is selected when a playlist is opened.
                    playlistSongs.addView(songRow(title, subtitle, entry.slot in removedPlaylistSlots) {
                        if (!removedPlaylistSlots.add(entry.slot)) removedPlaylistSlots.remove(entry.slot)
                        entry.slot in removedPlaylistSlots
                    })
                }
            }
        }
    }

    private fun loadPlaylists() {
        var loaded = emptyList<MusicPlaylists.ListEntry>()
        runWork("Reading playlists…", onSuccess = { loadedPlaylists = loaded; MusicPlaylistCache.save(act.applicationContext, loaded); removedPlaylistSlots.clear(); renderPlaylists() }, onFinish = { renderPlaylists() }) {
            loaded = BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Read playlists") { playlists(it) }
            DesyncStore.clear(act.applicationContext, BandSection.PLAYLISTS)
            if (loaded.size == 1) "Read 1 playlist." else "Read ${loaded.size} playlists."
        }
    }

    private fun savePlaylistChanges(original: MusicPlaylists.ListEntry) {
        if (removedPlaylistSlots.isEmpty()) { ui.toast("Select songs to remove first."); return }
        val removed = removedPlaylistSlots.toSet()
        runWork("Saving playlist…", onSuccess = { loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); removedPlaylistSlots.clear(); renderPlaylists() }) {
            BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Save playlist") { files ->
                val latest = playlists(files, 0, 30)
                if (latest.firstOrNull { it.name == original.name } != original)
                    throw PlaylistChanged("The playlist changed on the band. Refresh playlists, then save again.")
                writePlaylists(files, latest.map { if (it.name == original.name) it.copy(songs = it.songs.filterNot { song -> song.slot in removed }) else it }, 30)
            }
            "Saved ${original.name}."
        }
    }

    /** Reads one song's first 4,096 bytes on the band and returns its playlist fingerprint, or null when the slot holds no song. For a song whose
     * fingerprint the band index did not carry. A prefix read leaves the export open, hence the pause before the next session. */
    private fun readFingerprint(slot: Int, index: Int, count: Int): Pair<MusicBand.Slot, MusicPlaylists.Entry>? =
        BandLink.use(act.applicationContext, timeoutMs = 3 * 60_000L, who = "Playlist song") { files ->
            BandLink.reportProgress(index * 100 / count)
            val got = files.readPrefix(MusicTransfer.path(slot), 4096) ?: return@use null
            if (got.second > 4096) Thread.sleep(2300)
            BandLink.reportProgress((index + 1) * 100 / count)
            val parsed = MusicBand.parse(slot, got.first, got.second)
            if (parsed.state != MusicBand.State.TRACK) null else parsed to MusicPlaylists.fingerprint(slot, got.first)
        }

    private fun editPlaylist(list: MusicPlaylists.ListEntry) {
        var matched = emptyList<Int>()
        runWork("Opening the playlist…", afterBand = true, onSuccess = {
            selectedBandSlots.clear(); selectedBandSlots.addAll(matched); editingPlaylist = list.name
            renderBand(); selectPage(1)
            val missing = list.songs.size - matched.size
            ui.toast("Adjust the selection, then save ${list.name}." + when (missing) { 0 -> ""; 1 -> " 1 song is no longer on the band."; else -> " $missing songs are no longer on the band." })
        }) {
            val kept = list.songs.filterNot { it.slot in removedPlaylistSlots }
            // The confirmed listing (or a fresh scan) carries each song's fingerprint, so no song is read here; the band checks every member
            // again before playing it (watch/music_app.c, NOTE_PLAYLIST).
            val band = listing().first
            matched = kept.withIndex().mapNotNull { (i, entry) ->
                val listed = band.firstOrNull { it.slot == entry.slot }
                when {
                    listed == null || listed.state != MusicBand.State.TRACK -> null
                    listed.fingerprint != null -> entry.slot.takeIf { listed.fingerprint == entry }
                    else -> entry.slot.takeIf { readFingerprint(entry.slot, i, kept.size)?.second == entry }
                }
            }
            log("edit playlist ${list.name}: ${matched.size} of ${list.songs.size} members match the band")
            Quiet
        }
    }

    private fun deletePlaylist(name: String) {
        AppDialog.Builder(act).setTitle("Delete $name?").setMessage("This removes the playlist, not its songs.")
            .setNegativeButton("Cancel", null).setPositiveButton("Delete") { _, _ ->
                runWork("Deleting playlist…", onSuccess = { loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); renderPlaylists() }) {
                    BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Delete playlist") { files -> writePlaylists(files, playlists(files, 0, 30).filterNot { it.name == name }, 30) }
                    "Deleted $name."
                }
            }.show()
    }

    private fun initializePlaylists() {
        AppDialog.Builder(act).setTitle("Initialize playlists?")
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
        val lists = try { MusicPlaylists.read(files, BandLink.rangeCallback(from, to)) } catch (e: MusicPlaylists.Unreadable) {
            MusicPlaylistCache.clear(act.applicationContext); log("playlists: decode failed"); throw e
        }
        if (lists == null) { MusicPlaylistCache.clear(act.applicationContext); log("playlists: no file at ${MusicPlaylists.PATH}"); throw MusicPlaylists.Unreadable(true) }
        return lists
    }

    /** A playlist read failed: say why and offer another try, or an initialization (which erases the playlists). [retry] null: the user starts the action again. */
    private fun askPlaylistsUnreadable(e: MusicPlaylists.Unreadable, retry: (() -> Unit)?) {
        if (act.isFinishing || act.isDestroyed) return
        AppDialog.Builder(act).setTitle("Playlists unreadable")
            .setMessage((if (e.missing) "The band returned no playlist file. The connection may have dropped, or the band was reset. " else "The playlist file on the band is damaged. ") +
                "Try again first. If it keeps failing, initialize the playlists: this replaces all playlists on the band with an empty list and erases them. Songs are not removed.")
            .setNegativeButton("Cancel", null)
            .setNeutralButton(if (retry != null) "Try again" else "Close") { _, _ -> retry?.invoke() }
            .setPositiveButton("Initialize") { _, _ -> initializePlaylists() }.show()
    }

    /** The band's Music app did not answer or is outdated: tell the user what to do on the band, and offer to try again once they have. */
    private fun askBandAppNeeded(e: MusicMessages.UserError, retry: () -> Unit) {
        if (act.isFinishing || act.isDestroyed) return
        val outdated = e.message == MusicMessages.INDEX_OUTDATED
        AppDialog.Builder(act).setTitle(if (outdated) "Music app out of date" else "Band did not answer").setMessage(e.message)
            .setPositiveButton("Try again") { _, _ -> retry() }.setNegativeButton("Close", null).show()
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
        // No playlist file (a reset band) means no playlist can reference the slot: nothing to invalidate, and nothing is written.
        fun read() = try { MusicPlaylists.read(files, BandLink.rangeCallback(from, mid)) } catch (e: MusicPlaylists.Unreadable) {
            MusicPlaylistCache.clear(act.applicationContext); log("playlists: decode failed"); throw e
        }
        // A null read is a missing file or a failed open (indistinguishable): ask once more, then trust it only where the phone's catalog knows no member of this slot.
        val before = read() ?: run { Thread.sleep(500); read() }
        if (before == null) {
            val known = MusicPlaylistCache.load(act.applicationContext)
            if (!MusicPlaylists.missingFileAllowsSkip(known, slot)) { log("playlists: no file, but the last known catalog lists slot ${slot + 1}"); throw MusicPlaylists.Unreadable(true) }
            if (known == null) DesyncStore.flag(act.applicationContext, BandSection.PLAYLISTS, "no playlist file when slot ${slot + 1} changed; catalog unknown")
            log("playlists: no file; no known reference to slot ${slot + 1}"); BandLink.reportProgress(to); return
        }
        val after = MusicPlaylists.withoutSlot(before, slot)
        if (after != before) writePlaylists(files, after, mid, to) else BandLink.reportProgress(to)
    }

    /**
     * Worker thread. Asks the band to scan its slots, waits for that scan ([MusicIndexFetch]) and makes it the "On the band" listing: the band's
     * own scan after this request is as current as a full read, so it also clears the Music desync flag and confirms the listing. Commands call
     * it through [listing] only when the stored listing is not confirmed, and once after a check on the band failed. Throws a [MusicMessages.UserError] when the band does not answer in time.
     */
    private fun refreshFromIndex(cancelled: () -> Boolean = { false }): MusicIndex.Snapshot {
        act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) ui.setStatus(status, BandPrepare.TEXT) }
        val snap = MusicIndexFetch.require(act.applicationContext, cancelled)
        val list = MusicIndex.toSlots(snap)
        setBand(list)
        DesyncStore.clear(act.applicationContext, BandSection.MUSIC)
        log("listing from the fresh index: ${list.count { it.state == MusicBand.State.TRACK }} songs, ${list.size} slots up to the last file")
        act.runOnUiThread {
            if (act.isDestroyed || act.isFinishing) return@runOnUiThread
            selectedBandSlots.retainAll(list.filter { it.state == MusicBand.State.TRACK }.map { it.slot }.toSet())
            renderBand(); render()
        }
        return snap
    }

    /**
     * Worker thread. The listing a command plans from, and whether it was read from the band for this command: the stored one while it is
     * confirmed ([MusicBandCache.confirmed]: no time limit), else one fresh band scan ([refreshFromIndex]). Every write still checks its slots
     * on the band in its own session.
     */
    private fun listing(cancelled: () -> Boolean = { false }): Pair<List<MusicBand.Slot>, Boolean> {
        val ctx = act.applicationContext
        val cached = MusicBandCache.load(ctx)
        if (MusicBandCache.confirmed(cached, DesyncStore.isFlagged(ctx, BandSection.MUSIC))) {
            log("using the confirmed band listing from ${cached!!.at}: ${cached.slots.count { it.state == MusicBand.State.TRACK }} songs")
            return cached.slots to false
        }
        return MusicIndex.toSlots(refreshFromIndex(cancelled)) to true
    }

    private fun namePlaylist(existingName: String? = null) {
        if (selectedBandSlots.isEmpty()) return
        val input = ui.input("Playlist name"); if (existingName != null) input.setText(existingName)
        AppDialog.Builder(act).setTitle(if (existingName == null) "Create playlist" else "Replace playlist songs")
            .setView(input).setNegativeButton("Cancel", null).setPositiveButton("Save to band") { _, _ ->
                val name = input.text.toString().trim()
                val selected = selectedBandSlots.toList()
                val shown = bandSlots?.associateBy { it.slot }.orEmpty()      // what the user selected from
                runWork("Saving playlist…", afterBand = true) {
                    // The confirmed listing (or a fresh scan) has each song's fingerprint; the band checks every member again before playing it.
                    // A song the listing carries no fingerprint for is read from the band, and a mismatch there reads the band's scan once.
                    val (listed, fresh) = listing()
                    val band = listed.associateBy { it.slot }
                    val entries = try { selected.withIndex().map { (i, n) ->
                        val now = band[n]
                        if (now == null || shown[n]?.let { MusicBand.stillListed(now, it) } == false) {
                            log("playlist $name: slot ${n + 1} changed since it was selected")
                            throw MusicBand.ListingChanged("Song in slot ${n + 1} changed since it was selected.")
                        }
                        now.fingerprint?.takeIf { now.state == MusicBand.State.TRACK } ?: run {
                            val (live, fp) = readFingerprint(n, i, selected.size) ?: throw MusicBand.ListingChanged("Slot ${n + 1} holds no song.")
                            if (!MusicBand.stillListed(now, live)) throw MusicBand.ListingChanged("Song in slot ${n + 1} changed.")
                            fp
                        }
                    } } catch (e: MusicBand.ListingChanged) {
                        // The selection was made from a list that is not what the band holds: nothing was written; show the band's list again.
                        log("playlist $name: ${e.message}")
                        if (fresh) throw e
                        bandStale = true; saveBand()
                        return@runWork failedChange(MusicMessages.CHANGED, rescan = true)
                    }
                    BandLink.use(act.applicationContext, timeoutMs = 60_000L, who = "Save playlist") { files ->
                        val old = playlists(files, 0, 30)
                        if (existingName == null && old.any { it.name.equals(name, true) }) throw MusicMessages.UserError("A playlist with that name already exists.")
                        val updated = old.filterNot { it.name.equals(existingName, true) } + MusicPlaylists.ListEntry(name, entries)
                        writePlaylists(files, updated, 30)
                    }
                    act.runOnUiThread { selectedBandSlots.clear(); editingPlaylist = null; loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); renderPlaylists() }
                    log("playlist $name saved with slots ${selected.map { it + 1 }}")
                    "Saved playlist $name."
                }
            }.show()
    }

    private fun removeBandSelected() {
        val selected = selectedBandSlots.toList()
        if (selected.isEmpty()) return
        val shown = bandSlots?.associateBy { it.slot }.orEmpty()      // what the user selected from
        AppDialog.Builder(act).setTitle("Remove from band?").setMessage("Remove ${if (selected.size == 1) "1 song" else "${selected.size} songs"} from the band? Phone copies stay in the library. Playlist references to removed songs are also removed.")
            .setNegativeButton("Cancel", null).setPositiveButton("Remove") { _, _ ->
                runWork("Removing…", afterBand = true) {
                    var count = 0; var wrote = false; var fresh = false
                    try {
                        // The confirmed listing (or a fresh scan when it is in doubt): a selected song that is no longer the one the user saw stops
                        // everything before any write. MusicBand.clear then re-reads each slot's header in the session and refuses a changed song.
                        val originals = listing().also { fresh = it.second }.first.associateBy { it.slot }
                        for (n in selected) {
                            val now = originals[n]
                            if (now == null || shown[n]?.let { MusicBand.stillListed(now, it) } == false) {
                                log("remove: slot ${n + 1} changed since it was selected")
                                throw MusicBand.ListingChanged("Song in slot ${n + 1} changed since it was selected.")
                            }
                        }
                        wrote = true
                        bandStale = true; saveBand()   // confirmed again below once every clear is verified and patched into the cached list
                        // Read the catalog before mutation, then check the slot immediately before clearing it.
                        // A changed song must never cause playlist side effects. A verified clear can be followed by a failed catalog update; report that separately.
                        BandLink.use(act.applicationContext, timeoutMs = (selected.size * 45_000L).coerceIn(60_000L, 60 * 60_000L), who = "Remove band songs") { files ->
                            for ((i, n) in selected.withIndex()) {
                                fun at(part: Int) = (i * 2 + part) * 100 / (selected.size * 2)
                                act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) ui.setStatus(status, "Removing ${i + 1} of ${selected.size}…") }
                                BandLink.reportProgress(at(0))
                                val catalog = playlists(files, at(0), at(1))
                                MusicBand.clear(files, n) { current ->
                                    if (!MusicBand.stillListed(originals[n], current)) throw MusicBand.ListingChanged("Song in slot ${n + 1} changed.")
                                }
                                count++  // tombstone verified, even if playlist cleanup fails
                                log("remove: slot ${n + 1} cleared (${originals[n]?.track?.title})")
                                bandSlots?.let { cur -> bandSlots = MusicBand.withSlotAt(cur, MusicBand.clearedSlot(n)); saveBand() }
                                act.runOnUiThread { selectedBandSlots.remove(n) }
                                val after = catalog.map { it.copy(songs = it.songs.filterNot { entry -> entry.slot == n }) }
                                if (after != catalog) try {
                                    // Re-read before writing: don't replace a concurrently changed catalog.
                                    if (playlists(files, at(1), at(1)) != catalog) throw PlaylistChanged("Playlists changed on the band. Refresh playlists.")
                                    writePlaylists(files, after, at(1), at(2))
                                } catch (e: Exception) {
                                    DesyncStore.flag(act.applicationContext, BandSection.PLAYLISTS, "Song cleared; playlist cleanup incomplete: ${e.message}")
                                    throw e
                                }
                                BandLink.reportProgress(at(2))
                            }
                        }
                        bandStale = false; saveBand()
                        runCatching { MusicTransfer.requestRefresh(act.applicationContext) }.onFailure { log("remove: band refresh request failed: ${it.message}") }
                        MusicMessages.removeResult(count, selected.size)
                    } catch (e: Exception) {
                        log("remove failed after $count cleared: " + android.util.Log.getStackTraceString(e))
                        if (wrote) { bandStale = true; saveBand(); noteDesync(e, any = true) } else noteDesync(e)
                        // A changed song found before any write, in a cached listing: show the band's list again (one scan); a scan read for this command is current already.
                        failedChange(MusicMessages.removeResult(count, selected.size, e), e !is LinkException && (wrote || (e is MusicBand.ListingChanged && !fresh)))
                    }
                }
            }.show()
    }

    /** One band session per call: [MusicBand.list] starts a new one after each file whose header it read. */
    private fun bandSessions(): (work: (BandFiles) -> Unit) -> Unit = { work ->
        BandLink.use(act.applicationContext, timeoutMs = 3 * 60_000L, who = "Music slots") { files -> work(files) }
    }

    /** The failure of a command that may have changed the band: the toast now, then (when [rescan]) a best-effort new listing from the band's scan,
     * so the screen and the "on the band" marks show what the band holds. */
    private fun failedChange(text: String, rescan: Boolean): Any {
        if (!rescan) return Failed(text)
        act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) ui.toast(text, true) }
        runCatching { refreshFromIndex() }.onFailure { log("listing after a failure: ${it.message}") }
        return Quiet
    }

    /** "On the band" from the band's fresh scan; [quiet]: no toast on success (the automatic refresh when the page opens). */
    private fun refreshBand(quiet: Boolean = false) {
        if (quiet) autoTried = true
        runWork(BandPrepare.TEXT, afterBand = true) {
            val list = MusicIndex.toSlots(refreshFromIndex())
            val songs = list.count { it.state == MusicBand.State.TRACK }
            if (quiet) Quiet else if (songs == 1) "1 song on the band." else "$songs songs on the band."
        }
    }

    /** Diagnostic: the phone reads every slot header itself (slow, about a minute; works without the band's Music engine). */
    private fun fullSlotRead() {
        runWork("Reading every slot…", afterBand = true) {
            val list = MusicBand.list(bandSessions(), onSlot = { n -> BandLink.reportProgress(n * 100 / MusicTransfer.SLOTS); act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) ui.setStatus(status, "Reading every slot… $n") } })
            setBand(list)
            DesyncStore.clear(act.applicationContext, BandSection.MUSIC)      // a full read of every slot has replaced the copy
            act.runOnUiThread { selectedBandSlots.clear(); editingPlaylist = null }
            val songs = list.count { it.state == MusicBand.State.TRACK }
            log("full slot read: $songs songs in ${list.size} slots")
            if (songs == 1) "1 song on the band." else "$songs songs on the band."
        }
    }

    private fun addClicked() {
        if (importing) { stopImport.set(true); add.text = "Stopping…"; ui.enable(add, false); return }
        if (working) return
        AppDialog.Builder(act).setTitle("Add MP3").setItems(arrayOf("Choose files", "Choose a folder")) { _, which -> if (which == 0) pickFiles() else pickFolder() }.show()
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
        val known = snapshot(); val desynced = DesyncStore.isFlagged(act.applicationContext, BandSection.MUSIC)
        if (!working && known != null && !MusicBandCache.confirmed(known, desynced) && known.slots.any { it.state == MusicBand.State.TRACK })
            results.addView(ui.muted("Dimmed marks: on the band at the last read, not confirmed since. Refresh from band is under On the band."))
        tracks.filter { chosenArtist == null || it.artist.ifBlank { "Unknown artist" } == chosenArtist }.groupBy { it.artist.ifBlank { "Unknown artist" } }.forEach { (artist, songs) ->
            if (chosenArtist == null) results.addView(artistHeading(artist))
            songs.forEach { track ->
                // The same rule as the send's duplicate check (MusicDuplicates), against the last listing; dimmed while that one is in doubt.
                val onBand = runCatching {
                    known?.let { MusicBandCache.mark(it, desynced, MusicDuplicates.key(filePrefix(track.file), track.file.length())) }
                }.getOrNull() ?: MusicBandCache.Mark.NONE
                results.addView(songRow(track.title, "$artist · ${if (track.durationMs > 0) MusicBand.clock(track.durationMs) + " · " else ""}${track.codec.label} · ${BandSpace.size(track.bytes)}", track.id in selectedTracks, track, onBand) {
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
        AppDialog.Builder(act).setTitle("Remove from phone?")
            .setMessage("Remove ${tracks.size} selected songs from this phone's music library? Songs already on the band are not changed.")
            .setNegativeButton("Cancel", null).setPositiveButton("Remove") { _, _ ->
                if (tracks.any { it.id == preview.playingId }) preview.stop()
                var count = 0
                try {
                    for (track in tracks) { library.remove(track); selectedTracks.remove(track.id); count++ }
                    ui.toast(if (count == 1) "Removed 1 song from the phone." else "Removed $count songs from the phone.")
                } catch (e: Exception) { log("remove from phone failed: ${e.message}"); ui.toast("Removed $count of ${tracks.size} songs from the phone. Try again.", true) }
                render()
            }.show()
    }

    /** Ends the preview; also called from the Activity's onStop. */
    /** Each time the Music screen is shown: the pending-migration banner and dot ([BandMigration]) while unsettled, and the one-time update pop-up. */
    fun onShown() {
        BandMigration.refresh(act, migrateBanner, BandMigration.MUSIC.app)
        migrateDot?.visibility = if (BandMigration.notice(act, BandMigration.MUSIC.app)) View.VISIBLE else View.GONE
        syncShown()
        BandMigration.showPromptIfPending(act, BandMigration.MUSIC.app)
    }

    /**
     * Takes a listing another screen changed (a migration marks it stale, the automatic check replaces it) and asks for the automatic check of a stale
     * one ([MusicBandCache.checkOnShown]). Main thread; never while a command of this screen runs, which owns the listing and redraws at its end.
     */
    private fun syncShown() {
        if (working || !::results.isInitialized || act.isDestroyed || act.isFinishing) return
        val ctx = act.applicationContext
        val stored = MusicBandCache.load(ctx)
        val changed = stored != null && (stored.at != bandAt || stored.stale != bandStale)
        if (changed) { take(stored!!); autoTried = false }
        if (MusicBandCache.checkOnShown(stored, DesyncStore.isFlagged(ctx, BandSection.MUSIC), BandMigration.notice(ctx, BandMigration.MUSIC.app)))
            DesyncStore.flag(ctx, BandSection.MUSIC, "the list was marked as changed")
        if (changed) { renderBand(); render() }
    }
    /** The automatic check ended: show its listing and marks. */
    private val checkListener: () -> Unit = { if (!BandDataCheckJob.running) act.runOnUiThread { syncShown() } }

    fun stop() { preview.stop(); if (::results.isInitialized) render() }

    private fun confirmQueue(tracks: List<MusicTrack>) {
        if (working) return
        if (Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); ui.toast("Allow Nearby devices, then send again."); return
        }
        /** [resend]: songs the band already holds are removed from it and sent again, instead of skipped. */
        val go: (Boolean) -> Unit = { resend ->
                stopQueue.set(false); sendingQueue = true; preview.stop()
                setQueueControlsEnabled(false)
                runWork("Sending…", afterBand = true, onFinish = {
                    sendingQueue = false; setQueueControlsEnabled(true); renderPlaylists()
                }) {
                    val ctx = act.applicationContext
                    var done = 0; var skipped = 0; var queued = tracks.size; var wrote = false
                    var unverified = 0                       // songs written in the open session whose band check has not come back
                    val verified = HashSet<String>()         // track ids the band confirmed
                    var planned = emptyList<MusicTrack>()   // the last pass's songs to send (duplicates already left out and counted)
                    /** The band's free bytes from its own storage reading (it can be a few minutes old). */
                    fun freeBytes(): Long {
                        // The band answers the file open with its generic error (AT^FILE_EXPORT_FAIL) for a while after the position feed's long session
                        // (measured in the 2026-12-19 test-phone log: four sends in a row failed that way within 35 s of the feed closing, the next read worked). Each retry is a
                        // fresh session. Only a file that was read but is not a valid measurement means "open Music on the band".
                        for (tryNo in 1..MusicMessages.SPACE_TRIES) {
                            if (stopQueue.get()) throw java.util.concurrent.CancellationException()
                            val raw = BandLink.use(ctx, timeoutMs = 60_000L, who = "Music space") { files -> files.read(BandSpace.PATH, BandSpace.MAX) }
                            if (raw == null) {
                                log("send: the band refused the storage file (try $tryNo of ${MusicMessages.SPACE_TRIES})")
                                if (tryNo < MusicMessages.SPACE_TRIES) Thread.sleep(MusicMessages.SPACE_RETRY_MS)
                                continue
                            }
                            val space = BandSpace.parse(raw)
                            if (space != null) BandStorageStore.saveSpace(ctx, space, System.currentTimeMillis())
                            val free = when (space?.part) { 0 -> space.nand?.free; 1 -> space.user?.free; else -> null }
                            if (free != null) return free
                            log("send: no valid storage reading on the band"); throw MusicMessages.UserError(MusicMessages.NO_STORAGE_READING)
                        }
                        log("send: the band refused the storage file ${MusicMessages.SPACE_TRIES} times")
                        throw MusicMessages.UserError(MusicMessages.STORAGE_FILE_REFUSED)
                    }
                    /** One planning and transfer pass over [pending] against [listed] (slot i at index i); [fresh]: [listed] is the band's own scan for this command. */
                    fun attempt(listed: List<MusicBand.Slot>, pending: List<MusicTrack>, fresh: Boolean): String {
                        var band = listed
                        planned = pending      // a retry after a check below throws plans these again
                        val keys = pending.associateWith { MusicDuplicates.key(filePrefix(it.file), it.file.length()) }
                        var split = MusicDuplicates.split(pending, { keys.getValue(it) }, band)
                        if (split.onBand.isNotEmpty() && resend) {
                            // The user chose to replace what the band holds: clear those slots (playlist references first), then plan as for new songs.
                            if (stopQueue.get()) throw java.util.concurrent.CancellationException()
                            // Space before anything is cleared: the reading cannot include what the clear frees, so those songs' sizes count as free.
                            val freed = split.onBand.distinctBy { it.second }.sumOf { (_, slot) -> band.firstOrNull { it.slot == slot }?.fileBytes ?: 0L }
                            val need = pending.filter { it in split.send || split.onBand.any { (t, _) -> t == it } }.sumOf { it.file.length() } + MusicTransfer.RESERVE_BYTES
                            if (freeBytes() + freed < need) { log("send again: not enough space even with the cleared songs"); throw MusicMessages.UserError(MusicMessages.NO_SPACE) }
                            wrote = true; bandStale = true; saveBand()
                            BandLink.use(ctx, timeoutMs = (split.onBand.size * 60_000L).coerceIn(60_000L, 30 * 60_000L), who = "Replace band songs") { files ->
                                for ((t, slot) in split.onBand.distinctBy { it.second }) {
                                    val before = band.firstOrNull { it.slot == slot }
                                    invalidateSlot(files, slot)
                                    MusicBand.clear(files, slot) { current -> if (!MusicBand.stillListed(before, current)) throw MusicBand.ListingChanged("Song in slot ${slot + 1} changed.") }
                                    log("send: '${t.title}' cleared from slot ${slot + 1} to be sent again")
                                    band = MusicBand.withSlotAt(band, MusicBand.clearedSlot(slot)); bandSlots = band; saveBand()
                                }
                            }
                            split = MusicDuplicates.split(pending, { keys.getValue(it) }, band)
                        } else if (split.onBand.isNotEmpty() && !fresh) {
                            // A cached listing says the band holds these songs: read each header from the band before skipping it, so a band that was
                            // reset, replaced or changed elsewhere is not taken for done. A mismatch reads the band's scan once (ListingChanged).
                            BandLink.use(ctx, timeoutMs = (split.onBand.size * 30_000L).coerceIn(60_000L, 30 * 60_000L), who = "Check band songs") { files ->
                                for ((t, slot) in split.onBand) {
                                    val k = keys.getValue(t)
                                    val got = files.readPrefix(MusicTransfer.path(slot), 4096)
                                    val fp = got?.takeIf { it.first.isNotEmpty() }?.let { MusicPlaylists.fingerprint(slot, it.first) }
                                    val ok = got != null && fp != null && MusicBand.parse(slot, got.first, got.second).state == MusicBand.State.TRACK &&
                                        got.second == k.bytes && fp.hash1 == k.hash1 && fp.hash2 == k.hash2
                                    if (!ok) throw MusicBand.ListingChanged("Song in slot ${slot + 1} is not on the band as listed.")
                                }
                            }
                        }
                        skipped += split.onBand.size + split.repeated.size
                        split.onBand.forEach { (t, slot) -> log("send: '${t.title}' is already on the band in slot ${slot + 1}; skipped") }
                        split.repeated.forEach { t -> log("send: '${t.title}' is in the queue more than once; sent once") }
                        if (split.onBand.isNotEmpty() || split.repeated.isNotEmpty()) act.runOnUiThread { (split.onBand.map { it.first } + split.repeated).forEach { selectedTracks.remove(it.id) }; render() }
                        val queue = split.send; queued = done + queue.size; planned = queue
                        if (queue.isEmpty()) return MusicMessages.sendResult(done, queued, skipped, false)
                        val plan = MusicBandCache.plan(band, queue.size) ?: run {
                            log("send: ${queue.size} songs, free slots: ${band.count { it.state == MusicBand.State.EMPTY && it.fileBytes == MusicBand.TOMBSTONE.size.toLong() }} cleared, " +
                                "${band.count { it.state == MusicBand.State.EMPTY && it.fileBytes == 0L } + MusicTransfer.SLOTS - band.size} without a file")
                            throw MusicMessages.UserError(MusicMessages.NO_SLOTS)
                        }
                        log("send plan: slots ${plan.slots.map { it + 1 }}, exact markers ${plan.exact.map { it + 1 }}")
                        if (stopQueue.get()) throw java.util.concurrent.CancellationException()
                        // 2. Space, from the band's own storage reading (it can be a few minutes old).
                        val free = freeBytes()
                        if (stopQueue.get()) throw java.util.concurrent.CancellationException()
                        val totalBytes = queue.sumOf { it.file.length() }
                        val required = totalBytes + MusicTransfer.RESERVE_BYTES
                        if (free < required) { log("send: $free B free, $required B required including reserve"); throw MusicMessages.UserError(MusicMessages.NO_SPACE) }
                        if (totalBytes <= 0L) throw MusicMessages.UserError("The selected music files are empty.")
                        // 3. The transfer. The listing stays marked changed while songs are being written; each written song is patched into it from the
                        // file just sent, and the mark goes once every song is verified, so a queue that ends normally leaves an exact, confirmed listing.
                        var list = band
                        wrote = true
                        bandStale = true; saveBand()
                        var completedBytes = 0L
                        // Hybrid check (docs/android.md "Music upload verification"): each write hashes its source and asks the band to hash the stored
                        // slot while the next song uploads; at the end of a batch (or every MusicHashVerify.MAX_SLOTS songs) the band's results are
                        // collected in the same session. A mismatch is a failure; no answer falls back to the full read-back. A song counts as sent
                        // only once checked. A failed transfer escapes the session immediately. Never retry a partially written song.
                        MusicTransfer.timing.reset()
                        BandLink.use(ctx, timeoutMs = 60 * 60_000L, idleMs = 90_000L, who = "Music transfer") { files ->
                            var batch = MusicHashVerify.Batch.create()
                            /** The "Band not answering" popup (MusicHashVerify.NoAnswer): shown from this worker thread, closed by it when the band answers. */
                            val noAnswer = object : MusicHashVerify.NoAnswer {
                                private val readBack = java.util.concurrent.atomic.AtomicBoolean(false)
                                @Volatile private var dialog: AppDialog? = null
                                override fun show() {
                                    readBack.set(false)
                                    act.runOnUiThread {
                                        if (act.isDestroyed || act.isFinishing) return@runOnUiThread
                                        dialog = AppDialog.Builder(act).setTitle(MusicMessages.NO_ANSWER_TITLE).setMessage(MusicMessages.NO_ANSWER).setTone(AppDialog.Tone.ERROR)
                                            .setPositiveButton(MusicMessages.NO_ANSWER_WAIT, null)
                                            .setNegativeButton(MusicMessages.NO_ANSWER_READ_BACK) { _, _ -> readBack.set(true) }
                                            .show()
                                        ui.setStatus(status, "Waiting for the band to check the sent songs…")
                                    }
                                }
                                override fun readBack(): Boolean = readBack.get() || stopQueue.get()
                                override fun close() {
                                    act.runOnUiThread {
                                        dialog?.let { if (it.isShowing && !act.isDestroyed) it.dismiss() }; dialog = null
                                        if (!act.isDestroyed && !act.isFinishing) ui.setStatus(status, "Checking the sent songs on the band…")
                                    }
                                }
                            }
                            val unchecked = LinkedHashMap<Int, MusicTrack>()
                            fun settle() {
                                if (batch.isEmpty) return
                                act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) ui.setStatus(status, "Checking the sent songs on the band…") }
                                val r = MusicTransfer.settleBatch(files, batch, BandLink::activity, noAnswer = noAnswer)
                                for (slot in r.verified) unchecked[slot]?.let { t -> done++; verified += t.id; act.runOnUiThread { selectedTracks.remove(t.id) } }
                                unchecked.clear(); batch = MusicHashVerify.Batch.create()
                                r.failure()?.let { throw it }
                                unverified = 0
                            }
                            for ((i, track) in queue.withIndex()) {
                                if (stopQueue.get()) break
                                val dest = plan.slots[i]
                                val base = (completedBytes * 100 / totalBytes).toInt()
                                // Reads the destination again first (cleared marker or no file; the exact marker for a planned one) and throws
                                // MusicBand.ListingChanged before writing anything to it when the listing was wrong.
                                MusicTransfer.sendInSession(files, track.file, dest, before = { session -> invalidateSlot(session, dest, base, base) }, requireTombstone = dest in plan.exact, hash = batch) { percent ->
                                    BandLink.reportProgress(MusicTransfer.queuePercent(completedBytes, track.file.length(), totalBytes, percent))
                                    act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing && !stopQueue.get()) ui.setStatus(status, "Sending ${i + 1} of ${queue.size}… $percent%") }
                                }
                                log("send: '${track.title}' written to slot ${dest + 1}")
                                unchecked[dest] = track; unverified = unchecked.size
                                completedBytes += track.file.length()
                                list = MusicBand.withSlotAt(list, MusicBand.sentSlot(dest, filePrefix(track.file), track.file.length())); bandSlots = list; saveBand()
                                if (batch.full) settle()
                            }
                            settle()
                        }
                        // Every song written was verified (a failure would have left the session by an exception): the listing is exact again.
                        bandStale = false; saveBand()
                        runCatching { MusicTransfer.requestRefresh(ctx) }.onFailure { log("send: band refresh request failed: ${it.message}") }   // the band's own list
                        log("send: verified $done of $queued. " + MusicTransfer.timing.summary())
                        return MusicMessages.sendResult(done, queued, skipped, stopQueue.get())
                    }
                    try {
                        // 1. The listing: the confirmed one (no band read; the transfer re-reads every destination), else the band's fresh scan.
                        val (band, fresh) = listing { stopQueue.get() }
                        try {
                            attempt(band, tracks, fresh)
                        } catch (e: MusicBand.ListingChanged) {
                            // A destination was not as the cached listing said (nothing written to it, every earlier song verified): read the band's
                            // scan once and plan the rest again. A scan read for this command, or a song still waiting for its check, stops instead.
                            if (!MusicBandCache.retryAfter(e, fresh, unverified)) throw e
                            log("send: ${e.message} Reading the band's scan once and planning the rest again.")
                            act.runOnUiThread { if (!act.isDestroyed && !act.isFinishing) ui.toast(MusicMessages.RECHECK) }
                            // In doubt until the scan replaces it (refreshFromIndex clears both); a scan that fails leaves it so, with no second read.
                            bandStale = true; saveBand(); noteDesync(e)
                            wrote = false      // the scan holds everything written so far
                            val again = MusicIndex.toSlots(refreshFromIndex { stopQueue.get() })
                            attempt(again, planned.filterNot { it.id in verified }, true)
                        }
                    } catch (e: java.util.concurrent.CancellationException) {
                        log("send stopped before any write")
                        MusicMessages.sendResult(done, queued, skipped, true)
                    } catch (e: Exception) {
                        log("send failed after $done verified: " + android.util.Log.getStackTraceString(e))
                        if (wrote) { bandStale = true; saveBand(); noteDesync(e, any = true) } else noteDesync(e)
                        if (done > 0) runCatching { MusicTransfer.requestRefresh(ctx) }
                        // A destination found changed with every written song verified leaves an exact list apart from that slot, which is now
                        // flagged (the next command reads the band's scan); anything else may have changed slots: show the band's list again.
                        if (e is MusicPlaylists.Unreadable) act.runOnUiThread { askPlaylistsUnreadable(e, null) }
                        failedChange(MusicMessages.sendResult(done, queued, skipped, false, e), wrote && e !is LinkException && !(e is MusicBand.ListingChanged && unverified == 0))
                    }
                }
        }
        AppDialog.Builder(act).setTitle(if (tracks.size == 1) "Send 1 song?" else "Send ${tracks.size} songs?")
            .setMessage("The band is checked first: songs it already holds are skipped, and nothing is sent if the rest does not fit. Songs are sent one after another. A failure stops the queue; unsent songs stay selected.\n\nSend again removes the copies the band holds, with their playlist entries, and sends them anew; use it when a song on the band plays wrongly.")
            .setNegativeButton("Cancel", null).setNeutralButton("Send again") { _, _ -> go(true) }.setPositiveButton("Send") { _, _ -> go(false) }.show()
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

    /** A [runWork] result: a failure whose toast text is already summarized. */
    private class Failed(val text: String)
    /** A [runWork] result that shows nothing (the work already told the user, or ran on its own). */
    private object Quiet

    private fun log(msg: String) { try { android.util.Log.i("Music", msg) } catch (_: Throwable) { } }

    /**
     * Runs [work] on the worker. Its result is a toast: a String for success, [Failed] for a summarized failure, [Quiet] for none; a thrown exception
     * becomes a short failure toast ([MusicMessages.failure]) and its full text goes to the log (tag `Music`). The status line under the cards
     * shows only [message] and progress while the work runs.
     */
    private fun runWork(message: String, afterBand: Boolean = false, onSuccess: (() -> Unit)? = null, onFinish: (() -> Unit)? = null, work: () -> Any) {
        if (working) return
        working = true; ui.enable(add, false); ui.setStatus(status, message); render()
        if (sendingQueue) setQueueControlsEnabled(false)
        try {
            Execution.worker.execute {
                val result = runCatching(work)
                result.exceptionOrNull()?.let { log("$message failed: " + android.util.Log.getStackTraceString(it)) }
                act.runOnUiThread {
                    if (act.isDestroyed || act.isFinishing) return@runOnUiThread
                    working = false; ui.enable(add, true); loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); onFinish?.invoke()
                    ui.setStatus(status, "")
                    result.onSuccess { r ->
                        when (r) {
                            is Failed -> ui.toast(r.text, true)
                            is String -> ui.toast(r)
                            else -> {}
                        }
                    }.onFailure {
                        noteDesync(it)
                        if (it is MusicPlaylists.Unreadable) askPlaylistsUnreadable(it) { runWork(message, afterBand, onSuccess, onFinish, work) }
                        else if (it is MusicMessages.UserError && it.message in MusicMessages.BAND_APP_HINTS) askBandAppNeeded(it) { runWork(message, afterBand, onSuccess, onFinish, work) }
                        else ui.toast(MusicMessages.failure(it), true)
                    }
                    render(); if (afterBand) renderBand()
                    if (result.isSuccess) onSuccess?.invoke()
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) {
            working = false; ui.enable(add, true); loadedPlaylists = MusicPlaylistCache.load(act.applicationContext); onFinish?.invoke(); ui.setStatus(status, ""); ui.toast("Another task is running. Try again.", true); render()
        }
    }
}
