package dev.fit3.home

import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File
import kotlin.math.PI
import kotlin.math.log10
import kotlin.math.sin
import kotlin.math.sqrt

class AudioResamplerTest {
    private fun resample(src: Int, dst: Int, n: Int, signal: (Int) -> Double): Pair<FloatArray, FloatArray> {
        val l = ArrayList<Float>(); val r = ArrayList<Float>()
        val rs = AudioResampler(src, dst) { a, b -> l.add(a); r.add(b) }
        for (i in 0 until n) { val v = signal(i).toFloat(); rs.write(v, -v) }
        rs.finish()
        assertEquals(l.size, r.size)
        return l.toFloatArray() to r.toFloatArray()
    }

    /** SNR in dB of a resampled sine against the exact sine at the new rate (edges excluded: they see the zero history). */
    private fun sineSnr(src: Int, dst: Int, freq: Double, n: Int = src): Double {
        val (out, _) = resample(src, dst, n) { 0.5 * sin(2 * PI * freq * it / src) }
        var sig = 0.0; var err = 0.0
        for (k in 200 until out.size - 200) {
            val ideal = 0.5 * sin(2 * PI * freq * k / dst); val d = out[k] - ideal
            sig += ideal * ideal; err += d * d
        }
        return 10 * log10(sig / err)
    }

    @Test fun sameRateIsExactPassThrough() {
        val (l, r) = resample(48_000, 48_000, 1000) { sin(it * 0.1) }
        assertEquals(1000, l.size)
        for (i in 0 until 1000) { assertEquals(sin(i * 0.1).toFloat(), l[i], 0f); assertEquals(-sin(i * 0.1).toFloat(), r[i], 0f) }
    }

    @Test fun outputLengthIsCeilOfRatio() {
        for ((src, dst) in listOf(44_100 to 48_000, 22_050 to 48_000, 32_000 to 48_000, 8_000 to 48_000, 96_000 to 48_000, 88_200 to 48_000, 11_025 to 48_000)) {
            val n = 12_345
            val (l, _) = resample(src, dst, n) { 0.0 }
            assertEquals("$src -> $dst", (n.toLong() * dst + src - 1) / src, l.size.toLong())
        }
    }

    @Test fun upsamples44100WithHighFidelityAcrossTheAudioBand() {
        for (f in listOf(100.0, 1000.0, 5000.0, 10_000.0, 15_000.0, 19_000.0)) {
            val snr = sineSnr(44_100, 48_000, f)
            assertTrue("$f Hz: $snr dB", snr > 60)
        }
    }

    @Test fun otherRatesKeepTheirTones() {
        assertTrue(sineSnr(32_000, 48_000, 6_000.0) > 60)
        assertTrue(sineSnr(22_050, 48_000, 4_000.0) > 60)
        assertTrue(sineSnr(8_000, 48_000, 1_000.0) > 60)
        assertTrue(sineSnr(96_000, 48_000, 5_000.0) > 60)
        assertTrue(sineSnr(88_200, 48_000, 9_000.0) > 60)
    }

    @Test fun downsamplingRejectsContentAboveTheNewNyquist() {
        // 30 kHz at 96 kHz folds to 18 kHz at 48 kHz without a filter; the filter must remove it
        val (out, _) = resample(96_000, 48_000, 96_000) { 0.5 * sin(2 * PI * 30_000.0 * it / 96_000) }
        var e = 0.0; for (k in 400 until out.size - 400) e += out[k] * out[k]
        val rms = sqrt(e / (out.size - 800))
        assertTrue("rms $rms", 20 * log10(rms / (0.5 / sqrt(2.0))) < -60)
    }

    @Test fun leftAndRightAreIndependentAndDcPasses() {
        val (l, r) = resample(44_100, 48_000, 44_100) { 0.25 }
        for (k in 200 until l.size - 200) { assertEquals(0.25f, l[k], 1e-4f); assertEquals(-0.25f, r[k], 1e-4f) }
    }

    @Test fun rejectsAbsurdRates() {
        assertThrows(IllegalArgumentException::class.java) { AudioResampler(191_999, 48_000) { _, _ -> } }   // coprime with 48000 and wide: the exact polyphase table would be far too large
        assertThrows(IllegalArgumentException::class.java) { AudioResampler(0, 48_000) { _, _ -> } }
    }

    /** Host tool, not a check: FIT3_RESAMPLE_IN (raw s16le stereo) + FIT3_RESAMPLE_RATE + FIT3_RESAMPLE_OUT -> raw s16le stereo 48 kHz (feeds watch/codec-study/host/check_encoder.py). */
    @Test fun dumpResampledFileWhenAsked() {
        val input = System.getenv("FIT3_RESAMPLE_IN"); val out = System.getenv("FIT3_RESAMPLE_OUT"); val rate = System.getenv("FIT3_RESAMPLE_RATE")?.toIntOrNull()
        assumeTrue(input != null && out != null && rate != null)
        val bytes = File(input!!).readBytes(); val o = java.io.ByteArrayOutputStream()
        val rs = AudioResampler(rate!!, 48_000) { a, b ->
            for (v in floatArrayOf(a, b)) { val s = Math.round(v * 32768f).coerceIn(-32768, 32767); o.write(s and 255); o.write(s shr 8 and 255) }
        }
        var p = 0
        while (p + 4 <= bytes.size) {
            val l = (bytes[p].toInt() and 255) or (bytes[p + 1].toInt() shl 8); val r = (bytes[p + 2].toInt() and 255) or (bytes[p + 3].toInt() shl 8)
            rs.write(l.toShort() / 32768f, r.toShort() / 32768f); p += 4
        }
        rs.finish(); File(out!!).writeBytes(o.toByteArray())
    }
}
