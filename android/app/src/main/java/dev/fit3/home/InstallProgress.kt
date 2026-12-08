package dev.fit3.home

/**
 * The steps of one app install on the band, as a 0..100 progress figure. Weights follow the time each step takes (the slot reads pause 250 ms each,
 * so reading 16 slots is long next to sending a 20 KB app). When the target slot is known ([scanning] false) only that one slot is read first.
 * A caller that does not read the table again after the write passes `rereads = false`.
 */
object InstallProgress {
    enum class Phase { CHECK, WRITE, VERIFY, REREAD }
    data class Step(val phase: Phase, val done: Int, val total: Int)

    /** [rereads] false: the table is not read again after the write (the REREAD phase never happens), so its share goes to the other steps. */
    private fun weights(scanning: Boolean, rereads: Boolean) = when {
        scanning && rereads -> intArrayOf(35, 15, 15, 35)
        scanning -> intArrayOf(55, 22, 23, 0)
        rereads -> intArrayOf(4, 22, 22, 52)
        else -> intArrayOf(8, 46, 46, 0)
    }

    /** A settings file (tiles, shortcuts): the check read first 20 %, the write 40 %, the read-back 40 %. */
    fun cfgPercent(s: Step): Int {
        val part = if (s.total > 0) s.done.coerceIn(0, s.total).toDouble() / s.total else 0.0
        return when (s.phase) { Phase.CHECK -> 20 * part; Phase.WRITE -> 20 + 40 * part; else -> 60 + 40 * part }.toInt().coerceIn(0, 100)
    }

    fun percent(s: Step, scanning: Boolean, rereads: Boolean = true): Int {
        val w = weights(scanning, rereads); val before = (0 until s.phase.ordinal).sumOf { w[it] }
        val part = if (s.total > 0) s.done.coerceIn(0, s.total).toDouble() / s.total else 0.0
        return (before + w[s.phase.ordinal] * part).toInt().coerceIn(0, 100)
    }
}
