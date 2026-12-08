package dev.fit3.home.map

import kotlin.math.ceil

object Simplify {
    /** Douglas-Peucker (iterative); keeps first and last point. */
    fun douglasPeucker(pts: List<Pt>, tolerance: Double): List<Pt> {
        if (pts.size < 3) return pts.toList()
        val keep = BooleanArray(pts.size)
        keep[0] = true
        keep[pts.size - 1] = true
        val stack = ArrayDeque<IntArray>()
        stack.addLast(intArrayOf(0, pts.size - 1))
        while (stack.isNotEmpty()) {
            val (lo, hi) = stack.removeLast()
            if (hi - lo < 2) continue
            var worst = -1.0
            var idx = -1
            for (i in lo + 1 until hi) {
                val d = Geo.distToSegment(pts[i], pts[lo], pts[hi])
                if (d > worst) { worst = d; idx = i }
            }
            if (worst > tolerance) {
                keep[idx] = true
                stack.addLast(intArrayOf(lo, idx))
                stack.addLast(intArrayOf(idx, hi))
            }
        }
        return pts.filterIndexed { i, _ -> keep[i] }
    }

    /** Insert evenly spaced points so no segment is longer than [maxLen]. */
    fun cutLong(pts: List<Pt>, maxLen: Double = 128.0): List<Pt> {
        if (pts.isEmpty()) return pts
        val out = ArrayList<Pt>(pts.size)
        out.add(pts[0])
        for (i in 1 until pts.size) {
            val a = pts[i - 1]
            val b = pts[i]
            val n = ceil(Geo.dist(a, b) / maxLen).toInt()
            for (k in 1 until n) {
                val t = k.toDouble() / n
                out.add(Pt(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t))
            }
            out.add(b)
        }
        return out
    }
}
