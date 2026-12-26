// SPDX-License-Identifier: Apache-2.0
// Derived from fit3-reader (z4hida1i, Apache-2.0): the send flow of phone/src/fit3/reader (SendService, Sync), moved into the Band apps tab of this companion.
package dev.fit3.home

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.graphics.drawable.LayerDrawable
import android.graphics.drawable.ScaleDrawable
import android.text.format.DateUtils
import android.view.Gravity
import android.view.View
import android.widget.CheckBox
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException
import java.util.Locale

/**
 * The Reader card on the Reader band app's detail page (Band apps tab): the documents on the band, the storage limit, "Upload file" and "Show files".
 * Everything runs through the one band session of [BandLink] and reports through [BandUiJobs] like the other cards of the tab. The rules and formats:
 * [docs/reader-app.md](../../../../../../../../docs/reader-app.md).
 */
class ReaderSection(private val act: Activity, private val ui: Ui, private val host: Host) {
    /** What the Band apps card provides to its sections. */
    interface Host {
        fun errorText(e: Throwable): String
        fun busyElsewhere(): Boolean
        fun status(text: String, error: Boolean)
    }

    private class Item(val slot: Int, val gen: Int, val title: String, val pages: Int, val bytes: Long, val kind: Int, val page: Int)

    private val prefs = act.getSharedPreferences("reader", android.content.Context.MODE_PRIVATE)
    private val working get() = BandUiJobs.running

    private var quota: Long
        get() = QUOTAS[prefs.getInt("quota", 1).coerceIn(0, QUOTAS.size - 1)]
        set(v) { prefs.edit().putInt("quota", QUOTAS.indexOf(v).coerceAtLeast(0)).apply() }

    private fun cached(): List<Item> = runCatching {
        val a = JSONArray(prefs.getString("library", "[]"))
        List(a.length()) { val o = a.getJSONObject(it); Item(o.getInt("slot"), o.getInt("gen"), o.getString("title"), o.getInt("pages"), o.getLong("bytes"), o.getInt("kind"), o.optInt("page")) }
    }.getOrDefault(emptyList())

    private fun remember(entries: List<ReaderSync.Entry>) {
        val a = JSONArray(); for (e in entries) a.put(JSONObject().put("slot", e.slot).put("gen", e.gen).put("title", e.title).put("pages", e.pages).put("bytes", e.bytes).put("kind", e.kind).put("page", e.page))
        prefs.edit().putString("library", a.toString()).putLong("libraryAt", System.currentTimeMillis()).apply()
    }

    // ---- the card ----
    fun build(): View {
        val items = cached(); val at = prefs.getLong("libraryAt", 0L); val box = ui.column()
        val head = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        val titles = ui.column().apply { addView(ui.heading("Documents").apply { setPadding(0, 0, 0, 0) }) }
        if (at > 0) titles.addView(ui.muted("Updated " + DateUtils.getRelativeTimeSpanString(at, System.currentTimeMillis(), DateUtils.MINUTE_IN_MILLIS)))
        head.addView(titles, LinearLayout.LayoutParams(0, -2, 1f))
        head.addView(icon(R.drawable.ic_folder, "Show files") { showFiles() })
        head.addView(icon(R.drawable.ic_refresh, "Refresh from band") { readLibrary() }.also { ui.enable(it, !working) })
        box.addView(head)
        if (items.isEmpty()) box.addView(empty(at > 0)) else { box.addView(usage(items)); items.forEach { box.addView(row(it)) } }
        val upload = ui.primary("Upload file") { chooseFile() }; ui.enable(upload, !working)
        box.addView(upload, LinearLayout.LayoutParams(-1, ui.dp(48)).apply { topMargin = ui.dp(14) })
        return ui.card(box)
    }

    private fun icon(id: Int, label: String, onClick: () -> Unit) = ImageView(act).apply {
        setImageResource(id); setColorFilter(ui.color(R.color.text_secondary)); scaleType = ImageView.ScaleType.CENTER
        setBackgroundResource(R.drawable.bg_row); contentDescription = label; tooltipText = label
        layoutParams = LinearLayout.LayoutParams(ui.dp(44), ui.dp(44)); setOnClickListener { onClick() }
    }

    private fun empty(read: Boolean) = ui.column().apply {
        gravity = Gravity.CENTER_HORIZONTAL; setPadding(0, ui.dp(22), 0, ui.dp(12))
        addView(ImageView(act).apply { setImageResource(R.drawable.ic_doc_text); setColorFilter(ui.color(R.color.text_secondary)) }, LinearLayout.LayoutParams(ui.dp(40), ui.dp(40)))
        addView(ui.body(if (read) "No documents yet" else "Refresh to see what is on the band").apply { setPadding(0, ui.dp(8), 0, 0) })
    }

    /** How full the storage limit is; a tap changes the limit. */
    private fun usage(items: List<Item>) = ui.column().apply {
        val used = items.sumOf { it.bytes }
        addView(ProgressBar(act, null, android.R.attr.progressBarStyleHorizontal).apply {
            max = 1000; progress = (used * 1000 / quota).toInt().coerceIn(0, 1000)
            progressDrawable = LayerDrawable(arrayOf(ui.rounded(ui.color(R.color.surface_raised), 3), ScaleDrawable(ui.rounded(ui.accent, 3), Gravity.START, 1f, -1f))).apply { setId(0, android.R.id.background); setId(1, android.R.id.progress) }
        }, LinearLayout.LayoutParams(-1, ui.dp(6)))
        addView(ui.muted("${ReaderSync.mb(used)} of ${limit(quota)}  ▾").apply { setPadding(0, ui.dp(7), 0, 0) })
        setPadding(0, ui.dp(12), 0, ui.dp(8)); contentDescription = "Storage limit: ${ReaderSync.mb(used)} of ${limit(quota)} used"
        ui.enable(this, !working); setOnClickListener { chooseLimit(this) }
    }

    private fun count(pages: Int) = if (pages == 1) "1 page" else "$pages pages"
    private fun limit(n: Long) = "${n / 1_000_000} MB"
    private fun chooseLimit(old: View) {
        AppDialog.Builder(act).setTitle("Storage limit").setSingleChoiceItems(QUOTAS.map { limit(it) }.toTypedArray(), QUOTAS.indexOf(quota).coerceAtLeast(0)) { d, i ->
            quota = QUOTAS[i]; d.dismiss()
            (old.parent as? LinearLayout)?.let { p -> val at = p.indexOfChild(old); p.removeViewAt(at); p.addView(usage(cached()), at) }
        }.setNegativeButton(R.string.cancel, null).show()
    }

    /** One line that scrolls sideways when it does not fit: for document names and other text of unknown length. */
    private fun scrolling(t: TextView) = t.apply { setSingleLine(true); ellipsize = android.text.TextUtils.TruncateAt.MARQUEE; marqueeRepeatLimit = -1; isSelected = true }

    private fun row(it: Item) = LinearLayout(act).apply {
        orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; setPadding(0, ui.dp(6), 0, ui.dp(6))
        addView(ImageView(act).apply {
            setImageResource(when (it.kind) { ReaderPages.PDF -> R.drawable.ic_doc_pdf; ReaderPages.IMAGE -> R.drawable.ic_doc_picture; else -> R.drawable.ic_doc_text })
            setColorFilter(ui.accentText); scaleType = ImageView.ScaleType.CENTER; background = ui.rounded(ui.color(R.color.surface_raised), 12)
        }, LinearLayout.LayoutParams(ui.dp(44), ui.dp(44)))
        val pages = if (it.page > 0 && it.pages > 1) "Page ${it.page} of ${it.pages}" else count(it.pages)
        addView(ui.column().apply {
            addView(scrolling(ui.text(it.title, 16f)))
            addView(scrolling(ui.muted("$pages · ${ReaderSync.mb(it.bytes)}")))
        }, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = ui.dp(12) })
        addView(icon(R.drawable.ic_delete, "Remove ${it.title}") { confirmRemove(it) }.also { b -> ui.enable(b, !working) })
    }

    // ---- show files ----
    private fun showFiles() {
        AppDialog.Builder(act).setTitle("Show files")
            .setMessage("Open Storage manager on the band first.\n\nDocuments are stored there in numbered parts. To delete one, use the bin icon in this list instead.")
            .setPositiveButton("Open Storage") { _, _ -> openStorage?.invoke(ReaderFormat.DIR) }
            .setNegativeButton(R.string.cancel, null).show()
    }

    // ---- upload ----
    private fun chooseFile() {
        if (working) return
        val i = Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
        try { act.startActivityForResult(i, PICK) } catch (e: android.content.ActivityNotFoundException) { host.status("No file picker is available.", true) }
    }

    /** The system picker returned [uri]: asks how to draw it, then sends. */
    fun onPicked(uri: Uri) {
        if (working) return
        val name = ReaderPages.name(act.contentResolver, uri); val mime = act.contentResolver.getType(uri)
        val pdf = name.lowercase(Locale.ROOT).endsWith(".pdf") || mime == "application/pdf"
        val isImage = mime?.startsWith("image/") == true
        var size = prefs.getInt("textSize", 1).coerceIn(0, 2)
        var exact = false; var clean = prefs.getBoolean("clean", false)
        val view = ui.column()
        view.addView(scrolling(ui.body(name)))
        if (!isImage) view.addView(ui.selector("Text size", listOf("Small", "Medium", "Large"), { size }, { size = it }))
        if (pdf) {
            val ex = CheckBox(act).apply { text = "Keep page layout (larger)"; setTextColor(ui.color(R.color.text)); textSize = 15f; setOnCheckedChangeListener { _, on -> exact = on } }
            val cl = CheckBox(act).apply { text = "Clean scans"; setTextColor(ui.color(R.color.text)); textSize = 15f; isChecked = clean; setOnCheckedChangeListener { _, on -> clean = on } }
            view.addView(ex); view.addView(cl)
        }
        view.addView(ui.muted("About a minute per MB."))
        AppDialog.Builder(act).setTitle("Upload to Reader").setView(view)
            .setPositiveButton("Send") { _, _ ->
                prefs.edit().putInt("textSize", size).putBoolean("clean", clean).apply()
                send(uri, name, TEXT_PX[size], exact, clean)
            }.setNegativeButton(R.string.cancel, null).show()
    }

    // ---- jobs ----
    private fun adapter(f: BandFiles) = object : ReaderBand {
        override fun read(path: String, limit: Int) = f.read(path, limit)
        override fun write(path: String, data: ByteArray, progress: (Int, Int) -> Unit) = f.write(path, data, progress)
    }

    /** One band session with the Reader's folder created when the band has none yet. */
    private fun <T> session(timeoutMs: Long, block: (ReaderSync) -> T): T {
        val slots = cached().map { it.slot }.toSet()
        return BandLink.use(act.applicationContext, timeoutMs = timeoutMs, who = "Band apps") { files ->
            val band = adapter(files)
            BandStorageManager.withAppFolder({ p, n -> files.read(p, n) }, { p, d -> files.write(p, d) }, { Thread.sleep(it) }, "Reader") { block(ReaderSync(band, { it in slots })) }
        }
    }

    private fun start(busy: String): Boolean {
        if (working) return false
        if (android.os.Build.VERSION.SDK_INT >= 31 && act.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED) {
            act.requestPermissions(arrayOf(Manifest.permission.BLUETOOTH_CONNECT), 2); host.status(act.getString(R.string.tiles_allow_nearby), false); return false
        }
        if (host.busyElsewhere()) { host.status(BandLink.busyText(act.getString(R.string.map_send_busy)), true); return false }
        return BandUiJobs.begin("Band apps", busy)
    }

    /** Runs even when the Activity is gone (rotation, dark mode): [BandUiJobs] outlives it, and a job that is never finished would keep every band action refused. */
    private fun onUi(f: () -> Unit) = act.runOnUiThread(f)
    private fun fail(e: Throwable) { android.util.Log.w("Reader", "job failed: ${e.javaClass.simpleName}: ${e.message}", e); onUi { BandUiJobs.finish(if (e is IOException && e !is BandFiles.BandException) (e.message ?: "Failed") else host.errorText(e), true, true) } }
    /** On its own thread, not [Execution.worker]: an upload takes minutes and Home commands need that worker. [start] allows one job at a time. */
    private fun run(block: () -> Unit) { Thread({ try { block() } catch (e: Throwable) { fail(e) } }, "reader-job").start() }

    private fun readLibrary() {
        if (!start("Reading the Reader documents…")) return
        run {
            val n = session(SHORT_MS) { s -> s.tidy(); remember(s.entries()); s.entries().size }
            onUi { BandUiJobs.finish(if (n == 0) "No documents on the band." else "$n document${if (n == 1) "" else "s"} on the band.", false, true) }
        }
    }

    private fun confirmRemove(it: Item) {
        AppDialog.Builder(act).setTitle("Remove document?")
            .setView(ui.column().apply { addView(scrolling(ui.text(it.title, 16f))); addView(ui.muted("Its space is freed the next time Reader is open on the band.").apply { setPadding(0, ui.dp(6), 0, 0) }) })
            .setPositiveButton("Remove") { _, _ ->
                if (!start("Removing document…")) return@setPositiveButton
                run {
                    session(SHORT_MS) { s -> s.remove(it.gen); remember(s.entries()) }
                    onUi { BandUiJobs.finish("Document removed.", false, true) }
                }
            }.setNegativeButton(R.string.cancel, null).show()
    }

    private fun send(uri: Uri, name: String, textPx: Int, exact: Boolean, clean: Boolean) {
        if (!start("Preparing document…")) return
        run {
            val pages = ReaderPages(act.applicationContext, textPx, exact, clean) { d, of -> onUi { BandUiJobs.reportProgress(if (of <= 0) 0 else (d.toLong() * 30 / of).toInt(), "Preparing document…") } }
            val doc = pages.file(uri)
            if (doc.pages == 0) throw IOException("There is nothing to show in this file.")
            if (doc.bytes > quota) throw IOException("This document needs ${ReaderSync.mb(doc.bytes)}, over the ${ReaderSync.mb(quota)} limit. Raise the storage limit, or send fewer pages.")
            val q = quota
            val plan = session(SHORT_MS) { s -> s.plan(doc.bytes, doc.chunkCount(), q).also { remember(s.entries()) } }
            when (plan.result) {
                ReaderFormat.NO_ROOM -> throw IOException("There is no room for this document: it needs ${ReaderSync.mb(doc.bytes)}. Raise the storage limit, or remove a document.")
                ReaderFormat.CLEAN_FIRST -> throw IOException("The band has to free space first. Open Reader on the band, leave its list open for a minute, then send this again.")
            }
            val seconds = doc.bytes / 12_000
            val summary = "${count(doc.pages)}, ${ReaderSync.mb(doc.bytes)}, about ${maxOf(1L, seconds / 60)} min to send." + (if (pages.note.isEmpty()) "" else "\n\n${pages.note}")
            val confirmed = plan.evict.map { it.gen }.toSet()
            if (confirmed.isEmpty()) { transfer(doc, q, confirmed, pages.note); return@run }
            onUi {
                val cancelled = "Cancelled. Nothing was sent."
                if (act.isFinishing || act.isDestroyed) { BandUiJobs.finish(cancelled); return@onUi }
                var answered = false
                AppDialog.Builder(act).setTitle("Replace documents?").setCancelable(false)
                    .setView(ui.column().apply {
                        // The dialog goes away with its Activity without a button press: that is a "no".
                        addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
                            override fun onViewAttachedToWindow(v: View) {}
                            override fun onViewDetachedFromWindow(v: View) { if (!answered) { answered = true; BandUiJobs.finish(cancelled) } }
                        })
                        addView(ui.muted("Not enough room under the ${ReaderSync.mb(q)} limit. These will be removed:"))
                        plan.evict.forEach { addView(scrolling(ui.text(it.title, 16f)).apply { setPadding(0, ui.dp(8), 0, 0) }) }
                        addView(ui.muted("To send:").apply { setPadding(0, ui.dp(14), 0, 0) }); addView(scrolling(ui.text(doc.title, 16f))); addView(ui.muted(summary))
                    })
                    .setPositiveButton("Replace") { _, _ -> answered = true; run { transfer(doc, q, confirmed, pages.note) } }
                    .setNegativeButton(R.string.cancel) { _, _ -> answered = true; BandUiJobs.finish(cancelled) }.show()
            }
        }
    }

    private fun transfer(doc: ReaderFormat.Packed, q: Long, confirmed: Set<Int>, note: String) {
        val r = ReaderSync.Resume(); var attempt = 0
        val timeout = 120_000L + doc.bytes * 1000 / 10_000
        while (true) {
            try {
                session(timeout) { s ->
                    if (r.slot < 0) {
                        val again = s.plan(doc.bytes, doc.chunkCount(), q)
                        if (!again.evict.all { it.gen in confirmed }) throw IOException("The documents on the band changed. Send again.")
                    }
                    s.send(doc, q, { sent -> onUi { BandUiJobs.reportProgress(30 + (70 * sent / maxOf(1L, doc.bytes)).toInt(), "Sending ${ReaderSync.mb(sent)} of ${ReaderSync.mb(doc.bytes)}") } }, r)
                    remember(s.entries())
                }
                break
            } catch (e: IOException) {
                if (r.slot < 0 || attempt++ >= MAX_RECONNECTS || e is LinkException && e.kind == SyncError.DENIED) throw e
                onUi { BandUiJobs.reportProgress(30, "Reconnecting… (${attempt}/$MAX_RECONNECTS)") }
            }
        }
        onUi { BandUiJobs.finish("Document sent (${count(doc.pages)}). Open Reader on the band." + (if (note.isEmpty()) "" else " $note"), false, true) }
    }

    companion object {
        const val PICK = 49
        const val APP = "reader_app.f3x"
        private const val SHORT_MS = 90_000L
        private const val MAX_RECONNECTS = 4
        private val QUOTAS = longArrayOf(20_000_000L, 40_000_000L, 80_000_000L)
        private val TEXT_PX = intArrayOf(20, 24, 30)
        /** Opens the Storage tab on a band folder (set by MainActivity). */
        @JvmStatic var openStorage: ((String) -> Unit)? = null
    }
}
