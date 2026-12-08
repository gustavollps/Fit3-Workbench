package dev.fit3.home

import android.app.Activity
import android.app.AlertDialog
import android.graphics.Color
import android.text.TextUtils
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import java.util.concurrent.Executors

/** Two-column library picker. Snapshot decoding stays off the UI thread. */
object MapLibraryScreen {
    fun show(act: Activity, ui: Ui, library: MapLibrary, onSelect: (MapLibrary.Entry) -> Unit) {
        val entries = library.entries()
        if (entries.isEmpty()) {
            AlertDialog.Builder(act).setMessage("Create or download a map, then save it to your library.")
                .setPositiveButton("OK", null).show()
            return
        }
        val executor = Executors.newSingleThreadExecutor()
        val grid = ui.column().apply { setPadding(ui.dp(4), ui.dp(4), ui.dp(4), ui.dp(4)) }
        val scroll = ScrollView(act).apply { isFillViewport = false; addView(grid) }
        val dialog = AlertDialog.Builder(act).setTitle("My maps (${entries.size}/${MapLibrary.LIMIT})")
            .setView(scroll).setNegativeButton("Done", null).create()
        dialog.setOnDismissListener { executor.shutdownNow() }
        val grey = ui.color(R.color.text_secondary)
        val colors = intArrayOf(150, 120, 90, 70).map { Color.argb(it, Color.red(grey), Color.green(grey), Color.blue(grey)) }.toIntArray()

        entries.chunked(2).forEach { rowEntries ->
            val row = LinearLayout(act).apply { orientation = LinearLayout.HORIZONTAL }
            grid.addView(row, LinearLayout.LayoutParams(-1, -2))
            rowEntries.forEach { entry ->
                val card = ui.column().apply {
                    setBackgroundResource(R.drawable.bg_card)
                    clipToOutline = true
                    isClickable = true
                    isFocusable = true
                    contentDescription = "${entry.name}, open map actions"
                    setOnClickListener { dialog.dismiss(); onSelect(entry) }
                }
                val params = LinearLayout.LayoutParams(0, -2, 1f).apply {
                    setMargins(ui.dp(4), ui.dp(4), ui.dp(4), ui.dp(8))
                }
                row.addView(card, params)
                val thumbnail = FrameLayout(act).apply { background = ui.rounded(MapTab.BACKDROP, 0) }
                val map = MapPreviewView(act, colors, MapTab.ROUTE, MapTab.BACKDROP)
                thumbnail.addView(map, FrameLayout.LayoutParams(-1, -1))
                val overlay = View(act).apply { setOnClickListener { card.performClick() } }
                thumbnail.addView(overlay, FrameLayout.LayoutParams(-1, -1))
                card.addView(thumbnail, LinearLayout.LayoutParams(-1, ui.dp(110)))
                card.addView(ui.text(entry.name, 15f, bold = true).apply {
                    maxLines = 2; ellipsize = TextUtils.TruncateAt.END; gravity = Gravity.CENTER_VERTICAL
                    minHeight = ui.dp(58); setPadding(ui.dp(12), ui.dp(8), ui.dp(12), ui.dp(8))
                }, LinearLayout.LayoutParams(-1, -2))
                executor.execute {
                    val decoded = runCatching { library.preview(entry.id) }.getOrNull()
                    if (!Thread.currentThread().isInterrupted) act.runOnUiThread {
                        if (dialog.isShowing && !act.isFinishing && !act.isDestroyed) {
                            if (decoded != null) map.setMap(decoded)
                            else thumbnail.addView(ui.muted("Preview unavailable").apply { gravity = Gravity.CENTER }, 1, FrameLayout.LayoutParams(-1, -1))
                        }
                    }
                }
            }
            if (rowEntries.size == 1) row.addView(View(act), LinearLayout.LayoutParams(0, 1, 1f))
        }
        dialog.show()
    }
}
