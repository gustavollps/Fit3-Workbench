package dev.fit3.home

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.view.View

/** A rounded horizontal bar: [fraction] (0..1) of the track filled with [fill]. Used for install progress and for the band's storage. */
class UsageBar(ctx: Context, private val trackColor: Int, heightDp: Int = 10) : View(ctx) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val box = RectF()
    private val height = (heightDp * ctx.resources.displayMetrics.density).toInt()
    var fraction = 0.0; private set
    var fill = 0xFF4ADE80.toInt(); private set

    fun set(fraction: Double, fill: Int) { this.fraction = fraction.coerceIn(0.0, 1.0); this.fill = fill; invalidate() }

    override fun onMeasure(w: Int, h: Int) = setMeasuredDimension(getDefaultSize(suggestedMinimumWidth, w), height)

    override fun onDraw(c: Canvas) {
        val r = height / 2f
        paint.color = trackColor; box.set(0f, 0f, width.toFloat(), height.toFloat()); c.drawRoundRect(box, r, r, paint)
        if (fraction <= 0.0) return
        paint.color = fill; box.set(0f, 0f, maxOf(height.toFloat(), (width * fraction).toFloat()), height.toFloat()); c.drawRoundRect(box, r, r, paint)
    }
}
