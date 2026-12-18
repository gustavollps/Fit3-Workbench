package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder

class MusicOpusTest {
    /** Packed by watch/sbcpack.py pack_opus (three packets of 5, 30 and 12 bytes, pre-skip 120, title "Title", artist "Artist"). */
    private val pythonPacked = ("4633534202fd2301030000001e0078005469746c6500000000000000000000000000000000000000000000000000000041727469737400000000000000000000000000000000000000000000000000000500" +
        "fc010203041e00fc0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d0c00fc0102030405060708090a0b").chunked(2).map { it.toInt(16).toByte() }.toByteArray()

    private fun opusFile(vararg lengths: Int, mutate: (ByteArray) -> Unit = {}): ByteArray {
        val body = java.io.ByteArrayOutputStream()
        for (n in lengths) { body.write(n and 255); body.write(n shr 8); body.write(0xFC); repeat(n - 1) { body.write(it + 1) } }
        val b = opusMusicHeader(lengths.size, lengths.max(), "T", "A") + body.toByteArray(); mutate(b); return b
    }

    @Test fun headerMatchesThePythonPacker() {
        val mine = opusMusicHeader(3, 30, "Title", "Artist")
        assertArrayEquals(pythonPacked.copyOf(80), mine)
    }

    @Test fun validatorAcceptsPythonPackedV2AndOurOwnFile() {
        MusicTransfer.validateTrack(pythonPacked)
        MusicTransfer.validateTrack(opusFile(240, 300, 2, 2000))
    }

    @Test fun validatorStillAcceptsV1() {
        val b = ByteArray(80 + 83 * 2)
        "F3SB".toByteArray().copyInto(b); b[4] = 1; b[5] = 0xbd.toByte(); b[6] = 35; b[8] = 2; b[12] = 83
        for (i in 0..1) { val p = 80 + i * 83; b[p] = 0x9c.toByte(); b[p + 1] = 0xbd.toByte(); b[p + 2] = 35 }
        MusicTransfer.validateTrack(b)
    }

    private fun rejects(why: String, data: ByteArray) { assertThrows(why, Exception::class.java) { MusicTransfer.validateTrack(data) } }

    @Test fun validatorRejectsMalformedV2() {
        val good = opusFile(240, 300, 100)
        MusicTransfer.validateTrack(good)
        rejects("trailing byte", good + byteArrayOf(0))
        rejects("truncated", good.copyOf(good.size - 1))
        rejects("version 3", good.copyOf().also { it[4] = 3 })
        rejects("wrong SBC header byte", good.copyOf().also { it[5] = 0xBD.toByte() })
        rejects("wrong bitpool", good.copyOf().also { it[6] = 34 })
        rejects("codec byte 0", good.copyOf().also { it[7] = 0 })
        rejects("zero frames", good.copyOf().also { it[8] = 0 })
        rejects("more frames than records", good.copyOf().also { it[8] = 4 })
        rejects("fewer frames than records", good.copyOf().also { it[8] = 2 })
        rejects("pkt_max too small", good.copyOf().also { it[12] = 200.toByte(); it[13] = 0 })
        rejects("pkt_max too large for the data", good.copyOf().also { it[12] = 0xE8.toByte(); it[13] = 1 })
        rejects("pkt_max above the format limit", good.copyOf().also { it[12] = 0xD1.toByte(); it[13] = 7 })
        rejects("pre-skip 960", good.copyOf().also { it[14] = 0xC0.toByte(); it[15] = 3 })
        rejects("bad TOC", good.copyOf().also { it[80 + 2] = 0xF8.toByte() })
        rejects("packet length 1", good.copyOf().also { it[80] = 1; it[81] = 0 })
        rejects("packet length 0", good.copyOf().also { it[80] = 0; it[81] = 0 })
        rejects("packet longer than pkt_max", good.copyOf().also { it[80] = 0x2D; it[81] = 1 })   // 301 > 300
        rejects("empty after the header", good.copyOf(80))
        rejects("over the slot cap", ByteArray(MusicTransfer.SLOT_BYTES + 1))
    }

    @Test fun maxSlotSizedV2FileIsValidated() {
        // 4 KiB under the cap: ~ 100k packets of 320 bytes
        val frames = (MusicTransfer.SLOT_BYTES - 80 - 4096) / 322
        val body = ByteBuffer.allocate(frames * 322).order(ByteOrder.LITTLE_ENDIAN)
        repeat(frames) { body.putShort(320); body.put(0xFC.toByte()); body.put(ByteArray(319)) }
        MusicTransfer.validateTrack(opusMusicHeader(frames, 320, "T", "A") + body.array())
    }

    private fun fakeEncoder(sizes: IntArray = intArrayOf(240), seen: MutableList<FloatArray>? = null): (FloatArray) -> ByteArray {
        var n = 0
        return { pcm -> seen?.add(pcm.copyOf()); ByteArray(sizes[n++ % sizes.size]).also { it[0] = 0xFC.toByte() } }
    }

    @Test fun converterWritesRecordsPadsTheLastFrameAndProducesAValidFile() {
        val path = File.createTempFile("opus", ".bin")
        try {
            val seen = mutableListOf<FloatArray>()
            RandomAccessFile(path, "rw").use { f ->
                f.write(ByteArray(80))
                val c = PcmToOpus(fakeEncoder(intArrayOf(240, 250, 7), seen), f)
                repeat(48_000 + 100) { c.sample(16384, -8192, 48_000) }      // 50 full frames and a partial one of 100 samples
                c.finish()
                assertEquals(51, c.frames); assertEquals(250, c.packetMax)
                f.seek(0); f.write(opusMusicHeader(c.frames, c.packetMax, "Song", "Band"))
            }
            val data = path.readBytes()
            MusicTransfer.validateTrack(data)
            assertEquals(2, data[4].toInt()); assertEquals(0xFD, data[5].toInt() and 255); assertEquals(1, data[7].toInt())
            // the first sample of each channel and the zero padding of the last frame (the 48 kHz path is a pass-through)
            assertEquals(0.5f, seen[0][0], 0f); assertEquals(-0.25f, seen[0][1], 0f)
            assertEquals(1920, seen[0].size)
            assertEquals(0.5f, seen[50][198], 0f); assertEquals(-0.25f, seen[50][199], 0f); assertEquals(0f, seen[50][200], 0f); assertEquals(0f, seen[50][1919], 0f)
        } finally { path.delete() }
    }

    @Test fun converterResamples44100To48000() {
        val path = File.createTempFile("opus", ".bin")
        try {
            RandomAccessFile(path, "rw").use { f ->
                f.write(ByteArray(80))
                val c = PcmToOpus(fakeEncoder(), f)
                repeat(44_100) { c.sample(1000, 1000, 44_100) }
                c.finish()
                assertEquals(51, c.frames)       // 48,000 output samples = 50 frames, plus the flush frame
            }
        } finally { path.delete() }
    }

    @Test fun converterRefusesBadPacketsRateChangesAndOversize() {
        val path = File.createTempFile("opus", ".bin")
        try {
            RandomAccessFile(path, "rw").use { f ->
                val bad = PcmToOpus({ ByteArray(100) }, f)       // TOC 0 instead of 0xFC
                assertThrows(IllegalArgumentException::class.java) { repeat(960) { bad.sample(0, 0, 48_000) } }
            }
            RandomAccessFile(path, "rw").use { f ->
                val c = PcmToOpus(fakeEncoder(), f)
                c.sample(0, 0, 48_000)
                assertThrows(IllegalArgumentException::class.java) { c.sample(0, 0, 44_100) }
            }
            RandomAccessFile(path, "rw").use { f ->
                f.setLength(0); f.write(ByteArray(80))
                val c = PcmToOpus(fakeEncoder(), f, 80 + 2 * 242)
                val e = try { repeat(960 * 3) { c.sample(1, 1, 48_000) }; null } catch (e: IllegalArgumentException) { e }
                assertNotNull(e); assertTrue(e!!.message!!.contains("too long")); assertEquals(80L + 2 * 242, f.length())
            }
            RandomAccessFile(path, "rw").use { f ->
                val c = PcmToOpus({ ByteArray(2001).also { it[0] = 0xFC.toByte() } }, f)
                assertThrows(IllegalArgumentException::class.java) { repeat(960) { c.sample(0, 0, 48_000) } }
            }
        } finally { path.delete() }
    }

    @Test fun codecIsRecognisedFromTheHeader() {
        assertEquals(MusicCodec.OPUS_96, MusicCodec.of(pythonPacked.copyOf(8)))
        assertEquals(MusicCodec.SBC, MusicCodec.of(musicHeader(1, 83, "a", "b")))
    }

    @Test fun pickerLabelsNameTheTierAndEstimateTheTime() {
        assertEquals("Podcast · 48 kbps · ~4h30", MusicCodec.OPUS_48.pickerLabel)
        assertEquals("Balanced · 64 kbps · ~3h30", MusicCodec.OPUS_64.pickerLabel)
        assertEquals("Good · 96 kbps · ~2h20", MusicCodec.OPUS_96.pickerLabel)
        assertEquals("Excellent · 128 kbps · ~1h40", MusicCodec.OPUS_128.pickerLabel)
        assertEquals("SBC 44.1 kHz · if Opus stutters", MusicCodec.SBC.pickerLabel)
        assertEquals("Opus 48 kbps", MusicCodec.OPUS_48.label)          // rows keep the plain label
        assertEquals("50min", MusicPlaytime.text(3000)); assertEquals("1h00", MusicPlaytime.text(3600)); assertEquals("2h10", MusicPlaytime.text(7800))
    }

    @Test fun opusBitrateIsInferredFromAverageRate() {
        // 1,000 packets = 20 s: 96 kbit/s is 240,000 payload bytes, 64 kbit/s is 160,000.
        assertEquals(MusicCodec.OPUS_96, MusicCodec.opusByRate(1000, 80 + 240_000))
        assertEquals(MusicCodec.OPUS_64, MusicCodec.opusByRate(1000, 80 + 160_000))
        assertEquals(MusicCodec.OPUS_128, MusicCodec.opusByRate(1000, 80 + 320_000))
        assertEquals(MusicCodec.OPUS_96, MusicCodec.opusByRate(0, 80 + 160_000))
        assertEquals(MusicCodec.OPUS_48, MusicCodec.opusByRate(1000, 80 + 120_000))
        assertEquals(48_000, MusicCodec.OPUS_48.opusBitrate)
        val h = opusMusicHeader(1000, 250, "a", "b")
        assertEquals(MusicCodec.OPUS_64, MusicCodec.of(h, 80 + 160_000))
        assertEquals(MusicCodec.OPUS_96, MusicCodec.of(h, 80 + 240_000))
        assertEquals(64_000, MusicCodec.OPUS_64.opusBitrate); assertTrue(MusicCodec.OPUS_64.isOpus); assertFalse(MusicCodec.SBC.isOpus)
    }
}
