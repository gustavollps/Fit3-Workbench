package dev.fit3.home

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.view.View
import dev.fit3.home.map.DecodedMap

/** Draws a decoded band map fit to the view: roads grey by class (majors darker and wider), the route in the accent colour. */
class MapPreviewView(context: Context, private val roadColors: IntArray, private val routeColor: Int, private val backdrop: Int) : View(context), ZoomView {
    private var map: DecodedMap? = null
    private val roadPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND; strokeJoin = Paint.Join.ROUND }
    private val routePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND; strokeJoin = Paint.Join.ROUND; color = routeColor }
    private val waterPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND; strokeJoin = Paint.Join.ROUND; color = Color.rgb(65, 190, 240) }
    private val waterFill = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL; color = Color.rgb(65, 190, 240) }
    private val path = Path()
    override val zoom = MapZoom(this)
    var pins: List<MapPin> = emptyList(); set(value) { field = value; invalidate() }
    var onPinPress: ((Int, Int) -> Unit)? = null
    private var coords: FloatArray? = null
    init { zoom.onLongPress = { x, y ->
        val t = coords; if (t != null) {
            val p = zoom.contentPoint(x, y)
            val mx = ((p[0] - t[0]) / t[2] + t[3]).toInt()
            val my = (t[4] - (p[1] - t[1]) / t[2]).toInt()
            if (mx in -1_000_000..1_000_000 && my in -1_000_000..1_000_000) onPinPress?.invoke(mx, my)
        }
    } }

    fun setMap(m: DecodedMap?) { map = m; zoom.reset() }
    override fun onTouchEvent(event: android.view.MotionEvent) = zoom.onTouch(event)

    override fun onDraw(canvas: Canvas) {
        canvas.drawColor(backdrop)
        val m = map ?: return
        var minX = Int.MAX_VALUE; var maxX = Int.MIN_VALUE; var minY = Int.MAX_VALUE; var maxY = Int.MIN_VALUE
        fun grow(p: IntArray) { if (p[0] < minX) minX = p[0]; if (p[0] > maxX) maxX = p[0]; if (p[1] < minY) minY = p[1]; if (p[1] > maxY) maxY = p[1] }
        m.roads.forEach { r -> r.points.forEach(::grow) }; m.waterways.forEach { r -> r.points.forEach(::grow) }; m.waterAreas.forEach { a -> a.rings.forEach { it.forEach(::grow) } }; m.route.forEach(::grow)
        if (minX > maxX) return
        val pad = 12f * resources.displayMetrics.density
        val w = (maxX - minX).coerceAtLeast(1).toFloat(); val h = (maxY - minY).coerceAtLeast(1).toFloat()
        val scale = minOf((width - 2 * pad) / w, (height - 2 * pad) / h)
        val ox = (width - w * scale) / 2f; val oy = (height - h * scale) / 2f
        coords = floatArrayOf(ox, oy, scale, minX.toFloat(), maxY.toFloat())
        fun sx(x: Int) = ox + (x - minX) * scale
        fun sy(y: Int) = oy + (maxY - y) * scale      // y is north: flip
        val d = resources.displayMetrics.density / zoom.scale     // constant on-screen stroke width
        zoom.save(canvas)
        fun draw(points: List<IntArray>, paint: Paint) {
            path.reset()
            points.forEachIndexed { i, p -> if (i == 0) path.moveTo(sx(p[0]), sy(p[1])) else path.lineTo(sx(p[0]), sy(p[1])) }
            canvas.drawPath(path, paint)
        }
        for (area in m.waterAreas) {
            path.reset()
            path.fillType = Path.FillType.EVEN_ODD
            for (ring in area.rings) {
                ring.forEachIndexed { i, p -> if (i == 0) path.moveTo(sx(p[0]), sy(p[1])) else path.lineTo(sx(p[0]), sy(p[1])) }
                path.close()
            }
            canvas.drawPath(path, waterFill)
        }
        for (water in m.waterways) { waterPaint.strokeWidth = (if (water.cls == 0) 3f else 1.5f) * d; draw(water.points, waterPaint) }
        for (cls in 3 downTo 0) {          // minor first so majors sit on top
            roadPaint.color = roadColors[cls.coerceIn(0, roadColors.size - 1)]
            roadPaint.strokeWidth = (when (cls) { 0 -> 2.5f; 1 -> 2f; 2 -> 1.5f; else -> 1f }) * d
            m.roads.filter { it.cls == cls }.forEach { draw(it.points, roadPaint) }
        }
        routePaint.strokeWidth = 3.5f * d
        draw(m.route, routePaint)
        val pinPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.rgb(255, 202, 99); style = Paint.Style.FILL }
        val labelPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE; textSize = 12f * d; setShadowLayer(2f * d, d, d, Color.BLACK) }
        pins.forEach { pin ->
            val x = sx(pin.x); val y = sy(pin.y)
            canvas.drawCircle(x, y, 5f * d, pinPaint); canvas.drawText(pin.label, x + 8f * d, y - 6f * d, labelPaint)
        }
        zoom.restore(canvas)
    }
}
