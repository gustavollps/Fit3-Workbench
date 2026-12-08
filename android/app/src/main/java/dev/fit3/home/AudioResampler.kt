package dev.fit3.home

import kotlin.math.PI
import kotlin.math.ceil
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sin
import kotlin.math.sqrt

/**
 * Streaming stereo sample-rate converter: windowed-sinc (Kaiser, beta 7, about 70 dB stopband), exact rational polyphase.
 * The cut-off is half the lower of the two rates and the kernel is 48 taps wide at the output rate (wider when downsampling), so the transition band
 * (about 20 kHz to 24 kHz for 44.1 -> 48 kHz) lies above the 20 kHz that the Opus encoder keeps. The same rate is passed straight through.
 * Output sample k is the input at time k * srcRate / dstRate (no delay: the kernel is centred), the first inputs see zero history, [finish] flushes the tail
 * so the output length is ceil(inputs * dstRate / srcRate).
 */
internal class AudioResampler(private val srcRate: Int, private val dstRate: Int, private val emit: (Float, Float) -> Unit) {
    private val passThrough = srcRate == dstRate
    private val g = gcd(srcRate, dstRate)
    private val step = (srcRate / g).toLong()          // source samples advanced per `phases` output samples
    private val phases = (dstRate / g).toLong()
    private val half: Int
    private val taps: Int
    private val table: FloatArray
    private var bufL = FloatArray(0); private var bufR = FloatArray(0)
    private var count = 0
    private var base = 0L                               // absolute source index of buf[0]
    private var nextOut = 0L                            // index of the next output sample
    private var inputs = 0L
    private var finished = false

    init {
        require(srcRate in 1000..400_000 && dstRate in 1000..400_000) { "Unsupported sample rate" }
        if (passThrough) { half = 0; taps = 0; table = FloatArray(0) }
        else {
            half = ceil(HALF_WIDTH * max(1.0, srcRate.toDouble() / dstRate)).toInt()
            taps = 2 * half
            require(phases * taps <= MAX_TABLE) { "Unsupported sample rate $srcRate Hz" }
            table = buildTable()
            val cap = 4096 + taps
            bufL = FloatArray(cap); bufR = FloatArray(cap)
            base = -half.toLong(); count = half              // zero history
        }
    }

    /** One stereo input sample, values in -1..1. */
    fun write(l: Float, r: Float) {
        check(!finished) { "Resampler already finished" }
        if (passThrough) { emit(l, r); inputs++; return }
        append(l, r); inputs++; produce()
    }

    /** Flushes the tail; no more input is accepted afterwards. */
    fun finish() {
        if (finished) return
        finished = true
        if (passThrough) return
        repeat(half + 1) { append(0f, 0f) }
        produce()
    }

    val outputCount: Long get() = nextOut

    private fun append(l: Float, r: Float) {
        if (count == bufL.size) {
            val keepFrom = (nextOut * step / phases) - half + 1       // oldest source index still needed
            val drop = (keepFrom - base).toInt().coerceIn(0, count)
            System.arraycopy(bufL, drop, bufL, 0, count - drop); System.arraycopy(bufR, drop, bufR, 0, count - drop)
            count -= drop; base += drop
        }
        bufL[count] = l; bufR[count] = r; count++
    }

    private fun produce() {
        while (true) {
            val pos = nextOut * step
            val i = pos / phases
            if (finished && i >= inputs) return
            if (i + half >= base + count) return                       // needs source sample i + half
            val t = ((pos % phases) * taps).toInt()
            val start = (i - half + 1 - base).toInt()
            var accL = 0f; var accR = 0f
            for (j in 0 until taps) { val w = table[t + j]; accL += w * bufL[start + j]; accR += w * bufR[start + j] }
            emit(accL, accR); nextOut++
        }
    }

    /** table[p * taps + j] = kernel at source offset (p / phases) + (half - 1 - j) for tap j (source index i - half + 1 + j), each phase normalised to unit gain. */
    private fun buildTable(): FloatArray {
        val out = FloatArray((phases * taps).toInt())
        val fc = 0.5 * min(1.0, dstRate.toDouble() / srcRate)              // cycles per source sample
        val i0Beta = bessel0(BETA)
        for (p in 0 until phases.toInt()) {
            val frac = p.toDouble() / phases
            var sum = 0.0
            val row = DoubleArray(taps)
            for (j in 0 until taps) {
                val x = frac + (half - 1 - j)
                val a = x / half
                val w = if (a <= -1.0 || a >= 1.0) 0.0 else bessel0(BETA * sqrt(1 - a * a)) / i0Beta
                val s = if (x == 0.0) 1.0 else sin(2 * PI * fc * x) / (2 * PI * fc * x)
                row[j] = 2 * fc * s * w; sum += row[j]
            }
            for (j in 0 until taps) out[p * taps + j] = (row[j] / sum).toFloat()
        }
        return out
    }

    companion object {
        const val HALF_WIDTH = 24.0
        const val BETA = 7.0
        const val MAX_TABLE = 4_000_000L
        private fun gcd(a: Int, b: Int): Int { var x = a; var y = b; while (y != 0) { val t = x % y; x = y; y = t }; return x }
        private fun bessel0(x: Double): Double {
            var sum = 1.0; var term = 1.0; var k = 1
            while (term > 1e-12 * sum) { val h = x / (2 * k); term *= h * h; sum += term; k++ }
            return sum
        }
    }
}
