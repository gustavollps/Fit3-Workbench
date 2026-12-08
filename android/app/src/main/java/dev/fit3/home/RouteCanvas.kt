package dev.fit3.home

import android.view.View
import dev.fit3.home.map.*

/** The imported route on the prototype's map backdrop; an empty backdrop before a route exists. */
internal class RouteCanvas(context: android.content.Context) : View(context), ZoomView {
    var route: List<LatLon>? = null; set(v) { field = v; zoom.reset() }
    override val zoom = MapZoom(this)
    override fun onTouchEvent(event: android.view.MotionEvent) = zoom.onTouch(event)
    private val d0 = context.resources.displayMetrics.density
    private val bg = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply { color = MapTab.BACKDROP }
    private val line = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply { color = MapTab.ROUTE; style = android.graphics.Paint.Style.STROKE; strokeWidth = 4 * d0; strokeCap = android.graphics.Paint.Cap.ROUND; strokeJoin = android.graphics.Paint.Join.ROUND }
    private val dot = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply { color = 0xFFCDE0FF.toInt() }
    override fun onDraw(c: android.graphics.Canvas) {
        c.drawRoundRect(0f, 0f, width.toFloat(), height.toFloat(), 17 * d0, 17 * d0, bg)
        val r = route?.takeIf { it.size > 1 } ?: return
        // Equirectangular projection, fit with a margin and centred.
        val k = Math.cos(Math.toRadians(r.sumOf { it.lat } / r.size))
        val xs = r.map { it.lon * k }; val ys = r.map { -it.lat }
        val w = (xs.max() - xs.min()).coerceAtLeast(1e-9); val h = (ys.max() - ys.min()).coerceAtLeast(1e-9)
        val d = d0
        val m = 18 * d; val scale = minOf((width - 2 * m) / w, (height - 2 * m) / h)
        val ox = (width - w * scale) / 2 - xs.min() * scale; val oy = (height - h * scale) / 2 - ys.min() * scale
        val path = android.graphics.Path()
        xs.indices.forEach { i -> val x = (xs[i] * scale + ox).toFloat(); val y = (ys[i] * scale + oy).toFloat(); if (i == 0) path.moveTo(x, y) else path.lineTo(x, y) }
        line.strokeWidth = 4 * d / zoom.scale
        zoom.save(c)
        c.drawPath(path, line)
        listOf(0, xs.size - 1).forEach { i -> c.drawCircle((xs[i] * scale + ox).toFloat(), (ys[i] * scale + oy).toFloat(), 5 * d / zoom.scale, dot) }
        zoom.restore(c)
    }
}
