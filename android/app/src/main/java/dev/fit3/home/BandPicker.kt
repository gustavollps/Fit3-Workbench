package dev.fit3.home

import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout

/** A compact, honest illustration for a slot. Missing captures are stated explicitly. */
object BandPicker {
    fun preview(ui: Ui, name: String?, host: String?, tile: Boolean, radiusDp: Int = 20): View {
        val box = ui.column().apply {
            gravity = Gravity.CENTER
            background = GradientDrawable().apply { setColor(Color.BLACK); cornerRadius = ui.dp(radiusDp).toFloat() }
            layoutParams = LinearLayout.LayoutParams(ui.dp(134), ui.dp(210)).apply { gravity = Gravity.CENTER; topMargin = ui.dp(12); bottomMargin = ui.dp(12) }
            outlineProvider = android.view.ViewOutlineProvider.BACKGROUND; clipToOutline = true
        }
        val image = ImageView(ui.ctx).apply { layoutParams = LinearLayout.LayoutParams(-1, -1); scaleType = ImageView.ScaleType.FIT_CENTER; contentDescription = "${name ?: host ?: "App"} preview" }
        val available = name != null && if (tile) BandVisuals.tilePreview(image, name) else BandVisuals.detailPreview(image, name)
        if (available) box.addView(image) else {
            box.addView(ui.text(if (name == null && host != null) host else name ?: "Unknown app", 15f, Color.WHITE, true).apply { gravity = Gravity.CENTER })
            box.addView(ui.text(if (name == null && host != null) "No app assigned" else "No preview available", 12f, 0xFFAAAAAA.toInt()).apply { gravity = Gravity.CENTER; setPadding(0, ui.dp(12), 0, 0) })
        }
        return box
    }
    /** The same band body and screen proportions used by the Band tab's watch face. */
    fun framedTile(ui: Ui, name: String?, host: String?, widthDp: Int): View {
        val width = ui.dp(widthDp)
        val height = width * 562 / 392
        val scale = width / 392f
        val pad = (3 * scale).toInt()
        val inset = (6 * scale).toInt()
        val screenWidth = ((314 + 6) * scale).toInt() - 2 * inset
        val screenHeight = ((503 + 6) * scale).toInt() - 2 * inset
        return FrameLayout(ui.ctx).apply {
            layoutParams = LinearLayout.LayoutParams(width, height).apply { gravity = Gravity.CENTER }
            val screen = preview(ui, name, host, true, radiusDp = 10)
            addView(screen, FrameLayout.LayoutParams(screenWidth, screenHeight).apply {
                leftMargin = (35 * scale).toInt() - pad + inset
                topMargin = (32 * scale).toInt() - pad + inset
            })
            val frame = ImageView(ui.ctx).apply { scaleType = ImageView.ScaleType.FIT_XY; importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO }
            BandVisuals.bandFrame(frame)
            addView(frame, FrameLayout.LayoutParams(-1, -1))
        }
    }
    /** One choice in a picker (prototype .pick): the app icon and its name on #303030. */
    fun row(ui: Ui, label: String, name: String?, tile: Boolean, click: () -> Unit): View {
        val row = LinearLayout(ui.ctx).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
            background = ui.rounded(0xFF303030.toInt(), 16); setPadding(ui.dp(10), ui.dp(10), ui.dp(10), ui.dp(10))
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(8) }
            isClickable = true; setOnClickListener { click() }
        }
        val icon = ImageView(ui.ctx).apply { scaleType = ImageView.ScaleType.FIT_CENTER }
        if (BandVisuals.appIcon(icon, name)) row.addView(icon, LinearLayout.LayoutParams(ui.dp(44), ui.dp(44)).apply { marginEnd = ui.dp(12) })
        row.addView(ui.text(label, 15f))
        return row
    }
}
