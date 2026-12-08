package dev.fit3.home

import android.graphics.Rect
import android.view.HapticFeedbackConstants
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import android.view.ViewGroup

/** Pure part of a live reorder: [order] lists the item index at each position. */
object ReorderMath {
    /** Takes the item at position [from] out and puts it at [to]; the ones in between shift by one. */
    fun move(order: List<Int>, from: Int, to: Int): List<Int> {
        if (from !in order.indices || to !in order.indices || from == to) return order
        return order.toMutableList().also { val x = it.removeAt(from); it.add(to, x) }
    }
    /** Where item [k] (laid out at slot [k]) must be shifted to sit at position [pos]: the slot offset. */
    fun offset(slots: List<Pair<Int, Int>>, k: Int, pos: Int) = (slots[pos].first - slots[k].first) to (slots[pos].second - slots[k].second)
}

/**
 * A set of equal-sized cells (laid out in any grid) that the user reorders by holding one and dragging it over the others:
 * the others slide to make room as soon as the lifted cell is over a new spot, and the new order is given to [onCommit] on release
 * (item indices in their new positions). A tap calls [onTap]. Nothing here changes the layout: cells only get a translation,
 * which is reset when the gesture ends, so the caller rebuilds its views from the committed order.
 */
class ReorderGroup(
    private val items: List<View>,
    private val enabled: () -> Boolean,
    private val liftable: (Int) -> Boolean,
    private val onTap: (Int) -> Unit,
    private val onCommit: (List<Int>) -> Unit,
    private val dp: (Int) -> Int,
) {
    private var slots: List<Rect> = emptyList()
    private val corners get() = slots.map { it.left to it.top }
    private var order = items.indices.toMutableList()
    private var lifted = -1
    private var pos = -1

    fun install() = items.forEachIndexed { i, v -> v.setOnTouchListener(listener(i)) }

    private fun listener(i: Int): View.OnTouchListener {
        val slop = ViewConfiguration.get(items[i].context).scaledTouchSlop
        var downX = 0f; var downY = 0f; var moved = false
        val view = items[i]
        val lift = Runnable { if (!moved && enabled() && liftable(i) && lifted < 0) lift(i) }
        return View.OnTouchListener { v, e ->
            if (!enabled()) return@OnTouchListener false
            when (e.actionMasked) {
                MotionEvent.ACTION_DOWN -> { downX = e.rawX; downY = e.rawY; moved = false; v.isPressed = true; v.postDelayed(lift, ViewConfiguration.getLongPressTimeout().toLong()); true }
                MotionEvent.ACTION_MOVE -> {
                    if (lifted == i) { view.translationX = e.rawX - downX; view.translationY = e.rawY - downY; hover(e.rawX, e.rawY) }
                    else if (!moved && lifted < 0 && Math.hypot((e.rawX - downX).toDouble(), (e.rawY - downY).toDouble()) > slop) { moved = true; v.removeCallbacks(lift); v.isPressed = false }
                    true
                }
                MotionEvent.ACTION_UP -> {
                    v.removeCallbacks(lift); v.isPressed = false
                    if (lifted == i) release(i) else if (!moved) onTap(i)
                    true
                }
                MotionEvent.ACTION_CANCEL -> { v.removeCallbacks(lift); v.isPressed = false; if (lifted == i) cancel(i); true }
                else -> true
            }
        }
    }

    private fun lift(i: Int) {
        val view = items[i]
        slots = items.map { v -> val loc = IntArray(2); v.getLocationOnScreen(loc); Rect(loc[0], loc[1], loc[0] + v.width, loc[1] + v.height) }
        order = items.indices.toMutableList(); lifted = i; pos = i
        var p = view.parent
        while (p is ViewGroup) { p.clipChildren = false; p.clipToPadding = false; p = p.parent }
        view.parent?.requestDisallowInterceptTouchEvent(true)
        view.isPressed = false
        view.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS)
        view.scaleX = 1.12f; view.scaleY = 1.12f; view.elevation = dp(12).toFloat(); view.alpha = .92f; (view.parent as? View)?.elevation = dp(12).toFloat()
    }

    /** The lifted cell is over slot t: the others take the places the new order gives them, with a slide. */
    private fun hover(rawX: Float, rawY: Float) {
        val t = slots.indexOfFirst { it.contains(rawX.toInt(), rawY.toInt()) }
        if (t < 0 || t == pos) return
        order = ReorderMath.move(order, pos, t).toMutableList(); pos = t
        order.forEachIndexed { p, k ->
            if (k == lifted) return@forEachIndexed
            val (dx, dy) = ReorderMath.offset(corners, k, p)
            items[k].animate().translationX(dx.toFloat()).translationY(dy.toFloat()).setDuration(180).start()
        }
    }

    private fun reset() {
        items.forEach { v -> v.animate().cancel(); v.translationX = 0f; v.translationY = 0f; v.scaleX = 1f; v.scaleY = 1f; v.elevation = 0f; v.alpha = 1f; (v.parent as? View)?.elevation = 0f }
        lifted = -1; pos = -1
    }

    private fun release(i: Int) {
        val (dx, dy) = ReorderMath.offset(corners, i, pos)
        val final = order.toList()
        items[i].animate().translationX(dx.toFloat()).translationY(dy.toFloat()).scaleX(1f).scaleY(1f).alpha(1f).setDuration(120).withEndAction {
            reset()
            if (final != items.indices.toList()) onCommit(final)
        }.start()
    }

    private fun cancel(i: Int) {
        items.forEach { it.animate().translationX(0f).translationY(0f).setDuration(120).start() }
        items[i].animate().scaleX(1f).scaleY(1f).alpha(1f).setDuration(120).withEndAction { reset() }.start()
    }
}
