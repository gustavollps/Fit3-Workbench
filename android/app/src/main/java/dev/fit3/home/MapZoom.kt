package dev.fit3.home

import android.animation.ValueAnimator
import android.graphics.Canvas
import android.graphics.Matrix
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View

/**
 * Pinch-zoom (1x-8x, around the pinch focus), two-finger rotation and pan, one-finger pan when zoomed,
 * and double-tap to toggle zoom in/out (out = back to the fit view, north up). Views call [onTouch]
 * from onTouchEvent and wrap their drawing in [save]/[restore]; divide stroke widths by [scale] to keep
 * them constant on screen. At 1x a one-finger vertical drag is left to the parent ScrollView.
 * [rotation] is the clockwise angle in degrees of the map's north; [onChange] fires after any change.
 */
class MapZoom(private val view: View) {
    private val m = Matrix()
    private val tmp = FloatArray(9)
    private val pt = FloatArray(2)
    var onChange: (() -> Unit)? = null

    val scale: Float get() { m.getValues(tmp); return Math.hypot(tmp[Matrix.MSCALE_X].toDouble(), tmp[Matrix.MSKEW_Y].toDouble()).toFloat() }
    val rotation: Float get() { m.getValues(tmp); return Math.toDegrees(Math.atan2(tmp[Matrix.MSKEW_Y].toDouble(), tmp[Matrix.MSCALE_X].toDouble())).toFloat() }

    private var lastAngle = 0f
    private var lastFx = 0f
    private var lastFy = 0f
    private var animator: ValueAnimator? = null

    private val scaler = ScaleGestureDetector(view.context, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
        override fun onScale(d: ScaleGestureDetector): Boolean {
            val target = (scale * d.scaleFactor).coerceIn(1f, 8f)
            m.postScale(target / scale, target / scale, d.focusX, d.focusY); changed(); return true
        }
    })
    var onLongPress: ((Float, Float) -> Unit)? = null
    fun contentPoint(x: Float, y: Float): FloatArray {
        val inv = Matrix(); val p = floatArrayOf(x, y)
        if (m.invert(inv)) inv.mapPoints(p)
        return p
    }

    private val gestures = GestureDetector(view.context, object : GestureDetector.SimpleOnGestureListener() {
        override fun onDown(e: MotionEvent) = true
        override fun onLongPress(e: MotionEvent) { onLongPress?.invoke(e.x, e.y) }
        override fun onScroll(e1: MotionEvent?, e2: MotionEvent, dx: Float, dy: Float): Boolean {
            if (scale <= 1f || scaler.isInProgress) return false
            m.postTranslate(-dx, -dy); changed(); return true
        }
        override fun onDoubleTap(e: MotionEvent): Boolean {
            if (scale > 1.01f) reset() else { m.postScale(3f, 3f, e.x, e.y); changed() }
            return true
        }
    })

    fun reset() { animator?.cancel(); m.reset(); view.invalidate(); onChange?.invoke() }

    /** Rotate back to north up around the view centre (animated), keeping the zoom. */
    fun alignNorth() {
        animator?.cancel()
        val from = rotation
        if (Math.abs(from) < 0.01f) return
        animator = ValueAnimator.ofFloat(0f, 1f).apply {
            duration = 200
            addUpdateListener {
                val target = from * (1f - it.animatedFraction)
                m.postRotate(target - rotation, view.width / 2f, view.height / 2f); changed()
            }
            start()
        }
    }

    private fun changed() { clamp(); view.invalidate(); onChange?.invoke() }

    /** Keep the view centre over the content (it may be rotated, so test in content space). */
    private fun clamp() {
        val inv = Matrix(); if (!m.invert(inv)) return
        val cx = view.width / 2f; val cy = view.height / 2f
        pt[0] = cx; pt[1] = cy; inv.mapPoints(pt)
        val px = pt[0].coerceIn(0f, view.width.toFloat()); val py = pt[1].coerceIn(0f, view.height.toFloat())
        if (px == pt[0] && py == pt[1]) return
        pt[0] = px; pt[1] = py; m.mapPoints(pt)
        m.postTranslate(cx - pt[0], cy - pt[1])
    }

    private fun angle(e: MotionEvent) = Math.toDegrees(Math.atan2((e.getY(1) - e.getY(0)).toDouble(), (e.getX(1) - e.getX(0)).toDouble())).toFloat()

    fun onTouch(e: MotionEvent): Boolean {
        if (scale > 1f || e.pointerCount > 1) view.parent?.requestDisallowInterceptTouchEvent(true)
        if (e.pointerCount == 2) {
            val fx = (e.getX(0) + e.getX(1)) / 2f; val fy = (e.getY(0) + e.getY(1)) / 2f
            val a = angle(e)
            if (e.actionMasked == MotionEvent.ACTION_MOVE) {
                var da = a - lastAngle
                if (da > 180f) da -= 360f else if (da < -180f) da += 360f
                animator?.cancel()
                m.postRotate(da, fx, fy); m.postTranslate(fx - lastFx, fy - lastFy); changed()
            }
            lastAngle = a; lastFx = fx; lastFy = fy
        }
        scaler.onTouchEvent(e); gestures.onTouchEvent(e)
        if (e.actionMasked == MotionEvent.ACTION_UP || e.actionMasked == MotionEvent.ACTION_CANCEL) view.parent?.requestDisallowInterceptTouchEvent(false)
        return true
    }

    fun save(c: Canvas) { c.save(); c.concat(m) }
    fun restore(c: Canvas) = c.restore()
}

/** A map view driven by a [MapZoom]. */
interface ZoomView { val zoom: MapZoom }
