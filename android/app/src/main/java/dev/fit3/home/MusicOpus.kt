package dev.fit3.home

import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Music file format v2 (Opus), layout in watch/sbc_file.h and docs/music-opus.md "File format v2". */
internal object MusicFormat {
    const val HEADER = 80
    const val VERSION_SBC = 1
    const val VERSION_OPUS = 2
    const val OPUS_B1 = 0xFD            // SBC header byte 1 of the stream the band encodes from the decoded Opus: 48 kHz, joint, 16 blocks, 8 subbands, loudness
    const val OPUS_BITPOOL = 35         // the same bitpool as the SBC (v1) tracks
    const val OPUS_TOC = 0xFC           // CELT-only, fullband, 20 ms, one frame, stereo
    const val OPUS_PKT_MAX = 2000       // SBF_OPUS_PKT_MAX
    const val OPUS_BITRATE = 96_000
    const val OPUS_FRAME = 960          // samples per channel in one 20 ms packet
    const val OPUS_PRE_SKIP = 120       // F3OE_PRE_SKIP in cpp/opusenc.h

    fun fixedAscii(text: String, n: Int): ByteArray = ByteArray(n).also { out ->
        val encoded = text.toByteArray(Charsets.US_ASCII); encoded.copyInto(out, endIndex = minOf(encoded.size, n))
    }
}

/** Native CELT encoder (libopus 1.6.1 float, 96 kbit/s constrained VBR, complexity 10). One instance per track: it keeps the MDCT overlap between frames. */
internal class MusicOpusEncoder(bitrate: Int = MusicFormat.OPUS_BITRATE) : AutoCloseable {
    init { System.loadLibrary("fit3opus") }
    private external fun create(bitrate: Int): Long
    private external fun destroy(handle: Long)
    private external fun encode(handle: Long, samples: FloatArray): ByteArray?
    private var handle = create(bitrate).also { check(it != 0L) { "Cannot create audio encoder" } }
    /** 960 stereo frames interleaved, -1..1 -> one packet, TOC byte first. */
    fun frame(samples: FloatArray): ByteArray = encode(handle, samples) ?: error("Could not encode audio")
    override fun close() { if (handle != 0L) { destroy(handle); handle = 0 } }
}

internal fun opusMusicHeader(frames: Int, packetMax: Int, title: String, artist: String, preSkip: Int = MusicFormat.OPUS_PRE_SKIP): ByteArray {
    require(frames > 0 && packetMax in 2..MusicFormat.OPUS_PKT_MAX && preSkip in 0 until MusicFormat.OPUS_FRAME)
    val header = ByteBuffer.allocate(MusicFormat.HEADER).order(ByteOrder.LITTLE_ENDIAN)
    header.put("F3SB".toByteArray(Charsets.US_ASCII)); header.put(MusicFormat.VERSION_OPUS.toByte()); header.put(MusicFormat.OPUS_B1.toByte())
    header.put(MusicFormat.OPUS_BITPOOL.toByte()); header.put(1)                       // codec 1 = Opus
    header.putInt(frames); header.putShort(packetMax.toShort()); header.putShort(preSkip.toShort())
    header.put(MusicFormat.fixedAscii(title, 32)); header.put(MusicFormat.fixedAscii(artist, 32)); return header.array()
}

/**
 * Decoded PCM at any rate (mono is duplicated by the caller) -> 48 kHz stereo -> one Opus packet per 960 frames, each stored as u16 length + packet.
 * The caller reserves the 80 header bytes first and writes [opusMusicHeader] when [finish] is done.
 */
internal class PcmToOpus(private val encode: (FloatArray) -> ByteArray, private val out: RandomAccessFile, private val maxBytes: Long = MusicLibrary.MAX_BYTES) {
    private val buffer = FloatArray(MusicFormat.OPUS_FRAME * 2); private var used = 0
    private var resampler: AudioResampler? = null; private var sourceRate = 0
    var frames = 0; private set
    var packetMax = 0; private set
    private var written = MusicFormat.HEADER.toLong()

    fun sample(left: Short, right: Short, rate: Int) {
        if (sourceRate == 0) { sourceRate = rate; resampler = AudioResampler(rate, 48_000, ::emit) }
        require(sourceRate == rate) { "MP3 sample rate changed during decoding" }
        resampler!!.write(left / 32768f, right / 32768f)
    }

    private fun emit(l: Float, r: Float) {
        buffer[used++] = l; buffer[used++] = r
        if (used == buffer.size) flush()
    }

    private fun flush() {
        val packet = encode(buffer)
        require(packet.size in 2..MusicFormat.OPUS_PKT_MAX && (packet[0].toInt() and 255) == MusicFormat.OPUS_TOC) { "Encoder returned an incompatible Opus packet" }
        require(written + 2 + packet.size <= maxBytes) { "This track is too long for a band music slot (32 MiB maximum)" }
        out.write(byteArrayOf(packet.size.toByte(), (packet.size shr 8).toByte())); out.write(packet)
        written += 2 + packet.size; frames++; if (packet.size > packetMax) packetMax = packet.size; used = 0
    }

    /** Flushes the resampler tail and the last partial frame (zero padded). A final extra frame carries the encoder's 120-sample delay. */
    fun finish() {
        resampler?.finish()
        if (frames == 0 && used == 0) return
        java.util.Arrays.fill(buffer, used, buffer.size, 0f); flush()
    }
}
