package dev.fit3.home

import android.app.Activity
import android.app.Dialog
import android.content.res.ColorStateList
import android.graphics.Color
import android.view.Gravity
import android.widget.CheckBox
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.ScrollView
import dev.fit3.home.map.MapFile
import dev.fit3.home.map.MapLayers
import java.util.Locale
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicInteger

/** Preview the exact band file produced by each layer selection before applying it. */
object MapLayerEditor {
    fun show(act: Activity, ui: Ui, store: MapStore, onApplied: () -> Unit) {
        if (!store.hasLayerSource()) return
        val source = try { store.layerSourceFile.readBytes() } catch (_: Exception) {
            android.app.AlertDialog.Builder(act).setMessage("The downloaded map is no longer available. Download it again to choose layers.").setPositiveButton("OK", null).show()
            return
        }
        val dialog = Dialog(act, android.R.style.Theme_Translucent_NoTitleBar)
        val executor = Executors.newSingleThreadExecutor()
        val revision = AtomicInteger()
        var closed = false
        var latest: MapLayers? = null
        val initial = store.currentLayers
        val root = ui.column().apply {
            setPadding(ui.dp(20), ui.dp(20), ui.dp(20), ui.dp(16)); setBackgroundColor(0xFF111111.toInt())
            @Suppress("DEPRECATION")
            setOnApplyWindowInsetsListener { view, insets ->
                view.setPadding(ui.dp(20) + insets.systemWindowInsetLeft, ui.dp(20) + insets.systemWindowInsetTop,
                    ui.dp(20) + insets.systemWindowInsetRight, ui.dp(16) + insets.systemWindowInsetBottom)
                insets
            }
        }
        val heading = ui.heading("Choose map layers")
        val close = ui.secondary("Close") { dialog.dismiss() }
        root.addView(ui.titleRow(heading, null, close))
        root.addView(ui.muted("Choose what to include. The preview and file size update together."))
        val content = ui.column()
        val scroll = ScrollView(act).apply { isFillViewport = false; addView(content) }
        root.addView(scroll, LinearLayout.LayoutParams(-1, 0, 1f))
        val grey = ui.color(R.color.text_secondary)
        val colors = intArrayOf(150, 120, 90, 70).map { Color.argb(it, Color.red(grey), Color.green(grey), Color.blue(grey)) }.toIntArray()
        val preview = MapPreviewView(act, colors, MapTab.ROUTE, MapTab.BACKDROP)
        val frame = FrameLayout(act).apply {
            background = ui.rounded(MapTab.BACKDROP, 16); clipToOutline = true
            addView(preview, FrameLayout.LayoutParams(-1, -1))
        }
        content.addView(frame, LinearLayout.LayoutParams(-1, ui.dp(210)).apply { topMargin = ui.dp(16) })
        content.addView(ui.muted("Drag to move · pinch to zoom"))
        val size = ui.text("Calculating…", 17f, bold = true).apply { setPadding(0, ui.dp(16), 0, 0) }
        val detail = ui.muted("")
        val bar = ProgressBar(act, null, android.R.attr.progressBarStyleHorizontal).apply { max = 1000 }
        content.addView(size); content.addView(detail)
        content.addView(bar, LinearLayout.LayoutParams(-1, ui.dp(8)).apply { topMargin = ui.dp(10); bottomMargin = ui.dp(12) })
        content.addView(ui.heading("Included layers"))
        val boxes = ArrayList<CheckBox>()
        val labels = listOf("Main roads", "Secondary roads", "Minor streets", "Paths & tracks", "Waterways", "Lakes & water")
        val checked = (0..3).map { it in initial.roadClasses } + listOf(initial.waterways, initial.waterAreas)
        labels.chunked(2).forEachIndexed { rowIndex, pair ->
            val row = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL }
            content.addView(row, LinearLayout.LayoutParams(-1, -2))
            pair.forEachIndexed { column, label ->
                val index = rowIndex * 2 + column
                val box = CheckBox(act).apply {
                    text = label; textSize = 14f; setTextColor(ui.color(R.color.text)); isChecked = checked[index]
                    buttonTintList = ColorStateList.valueOf(0xFFA7C8FF.toInt())
                    background = ui.rounded(0xFF292929.toInt(), 12)
                    minHeight = ui.dp(56); gravity = Gravity.CENTER_VERTICAL
                    setPadding(ui.dp(8), ui.dp(4), ui.dp(8), ui.dp(4))
                }
                boxes.add(box)
                row.addView(box, LinearLayout.LayoutParams(0, -2, 1f).apply { setMargins(if (column == 0) 0 else ui.dp(4), ui.dp(4), if (column == 0) ui.dp(4) else 0, ui.dp(4)) })
            }
        }
        val apply = ui.primary("Use this map") {
            latest?.let { MapJob.applyLayers(act, store, it); dialog.dismiss(); onApplied() }
        }
        root.addView(apply, LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(10) })
        fun update() {
            val selected = MapLayers((0..3).filter { boxes[it].isChecked }.toSet(), boxes[4].isChecked, boxes[5].isChecked)
            val requested = revision.incrementAndGet()
            latest = null; ui.enable(apply, false); size.text = "Calculating…"; detail.text = ""
            executor.execute {
                if (requested != revision.get()) return@execute
                val result = runCatching { val built = MapFile.filter(source, selected); built to MapFile.decode(built.bytes) }
                if (requested != revision.get()) return@execute
                act.runOnUiThread {
                    if (!closed && requested == revision.get() && !act.isFinishing && !act.isDestroyed) {
                        result.onSuccess { (built, map) ->
                            preview.setMap(map)
                            val kb = built.bytes.size / 1024.0
                            size.text = String.format(Locale.getDefault(), "%.1f / %d KiB", kb, MapFile.BUDGET_BYTES / 1024)
                            val fits = built.bytes.size <= MapFile.BUDGET_BYTES
                            size.setTextColor(ui.color(if (fits) R.color.text else R.color.danger))
                            detail.text = if (fits) "Ready for the band" else "Over the band limit. Remove layers or choose a smaller area."
                            bar.progress = ((built.bytes.size.toLong() * 1000 / MapFile.BUDGET_BYTES).coerceAtMost(1000)).toInt()
                            bar.progressTintList = ColorStateList.valueOf(ui.color(if (fits) R.color.success else R.color.danger))
                            latest = selected; ui.enable(apply, true)
                        }.onFailure { size.text = "Could not preview these layers"; detail.text = it.message ?: "Try a smaller area." }
                    }
                }
            }
        }
        boxes.forEach { it.setOnCheckedChangeListener { _, _ -> update() } }
        dialog.setOnDismissListener { closed = true; revision.incrementAndGet(); executor.shutdownNow() }
        dialog.setContentView(root)
        dialog.show()
        dialog.window?.apply { setLayout(-1, -1); setBackgroundDrawableResource(android.R.color.transparent) }
        update()
    }
}
