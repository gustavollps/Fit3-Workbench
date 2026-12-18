package dev.fit3.home

import android.content.Context
import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaMetadataRetriever
import android.net.Uri
import org.json.JSONObject
import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.UUID

/** A track is stored privately on the phone in the exact format sent to the band. */
data class MusicTrack(val id: String, val title: String, val artist: String, val file: File, val bytes: Long, val codec: MusicCodec = MusicCodec.SBC, val durationMs: Long = 0)

/**
 * What an imported track is converted to: Opus 128, 96, 64 or 48 kbit/s (file v2, 48 kHz, 96 is the default) or SBC (file v1, 44.1 kHz pass-through on the band).
 * [label] is the plain name used in track rows; [tier] and [pickerLabel] are the friendly name and the choice list text.
 */
enum class MusicCodec(val label: String, val opusBitrate: Int = 0, val tier: String = "") {
    OPUS_128("Opus 128 kbps", 128_000, "Excellent"), OPUS_96("Opus 96 kbps", 96_000, "Good"), OPUS_64("Opus 64 kbps", 64_000, "Balanced"),
    OPUS_48("Opus 48 kbps", 48_000, "Podcast"), SBC("SBC 44.1 kHz");
    /** The choice list text: friendly name, rate and the estimated playtime of a nearly empty band ("Podcast · 48 kbps · ~4h30"); SBC says when to use it. */
    val pickerLabel: String get() = if (isOpus) "$tier · ${opusBitrate / 1000} kbps · ~${MusicPlaytime.text(MusicPlaytime.seconds(opusBitrate))}" else "$label · if Opus stutters"
    val isOpus get() = opusBitrate > 0
    companion object {
        /**
         * The codec a stored .f3sb file is, from its header version byte. The v2 header does not record the encoder bit rate, so an Opus
         * file is told apart by its average rate (file bytes over duration) when [fileBytes] and the packet count at header bytes 8..11 are known:
         * nearest of the Opus rates; otherwise it is reported as 96.
         */
        fun of(header: ByteArray, fileBytes: Long = 0): MusicCodec {
            if (header.size <= 4 || header[4].toInt() != MusicFormat.VERSION_OPUS) return SBC
            if (header.size < 12 || fileBytes <= MusicFormat.HEADER) return OPUS_96
            val frames = ByteBuffer.wrap(header, 8, 4).order(ByteOrder.LITTLE_ENDIAN).int.toLong() and 0xFFFFFFFFL
            return opusByRate(frames, fileBytes)
        }
        fun opusByRate(frames: Long, fileBytes: Long): MusicCodec {
            if (frames <= 0 || fileBytes <= MusicFormat.HEADER) return OPUS_96
            val bps = (fileBytes - MusicFormat.HEADER) * 8L * 50L / frames      // 50 packets per second
            return listOf(OPUS_128, OPUS_96, OPUS_64, OPUS_48).minByOrNull { kotlin.math.abs(it.opusBitrate - bps) }!!
        }
    }
}

/**
 * Playtime estimate for the codec picker only. [ESTIMATE_BYTES] is a rough figure for the room a band offers; it is never shown and is not the band's
 * free-space reading, which the transfer checks use. Each 20 ms packet also costs [PACKET_OVERHEAD_BPS] for its length prefix.
 */
object MusicPlaytime {
    const val ESTIMATE_BYTES = 100_000_000L
    const val PACKET_OVERHEAD_BPS = 800                        // u16 length per packet, 50 packets per second
    fun seconds(opusBitrate: Int): Long = ESTIMATE_BYTES * 8L / (opusBitrate + PACKET_OVERHEAD_BPS)
    /** "4h30" or "50min": rounded to 10 minutes. */
    fun text(seconds: Long): String {
        val minutes = (seconds + 300L) / 600L * 10L
        return if (minutes < 60) "${minutes}min" else "${minutes / 60}h${"%02d".format(minutes % 60)}"
    }
}

class MusicLibrary(private val context: Context) {
    private val directory = File(context.filesDir, "music-bank").apply { mkdirs() }

    fun list(): List<MusicTrack> = directory.listFiles { f -> f.extension == "json" }.orEmpty().mapNotNull { meta ->
        runCatching {
            val json = JSONObject(meta.readText()); val id = meta.nameWithoutExtension
            val audio = File(directory, "$id.f3sb")
            require(audio.isFile && audio.length() in 81..MAX_BYTES)
            val head = ByteArray(12).also { b -> audio.inputStream().use { it.read(b) } }
            MusicTrack(id, json.getString("title"), json.getString("artist"), audio, audio.length(), MusicCodec.of(head, audio.length()), MusicBand.durationOfHeader(head))
        }.getOrNull()
    }.sortedWith(compareBy(String.CASE_INSENSITIVE_ORDER, MusicTrack::artist).thenBy(String.CASE_INSENSITIVE_ORDER, MusicTrack::title))

    fun remove(track: MusicTrack) {
        require(track.id.matches(Regex("[a-f0-9-]{36}")))
        val audio = File(directory, "${track.id}.f3sb"); val meta = File(directory, "${track.id}.json")
        check(!audio.exists() || audio.delete()) { "Could not remove ${track.title}" }
        check(!meta.exists() || meta.delete()) { "Could not remove metadata for ${track.title}" }
    }

    /** Blocking: run off the UI thread. A failed import leaves no partial track. */
    fun importMp3(uri: Uri, codec: MusicCodec = MusicCodec.OPUS_96, progress: (Int) -> Unit = {}): MusicTrack {
        val metadata = MediaMetadataRetriever()
        val title: String; val artist: String
        try {
            metadata.setDataSource(context, uri)
            title = metadata.extractMetadata(MediaMetadataRetriever.METADATA_KEY_TITLE)?.trim().takeUnless { it.isNullOrEmpty() } ?: "Untitled"
            artist = metadata.extractMetadata(MediaMetadataRetriever.METADATA_KEY_ARTIST)?.trim().takeUnless { it.isNullOrEmpty() } ?: "Unknown artist"
        } finally { metadata.release() }
        val id = UUID.randomUUID().toString(); val tmp = File(directory, "$id.tmp")
        val audio = File(directory, "$id.f3sb"); val meta = File(directory, "$id.json")
        try {
            if (codec.isOpus) convertMp3ToOpus(context, uri, tmp, title, artist, codec.opusBitrate, progress) else convertMp3(context, uri, tmp, title, artist, progress)
            check(tmp.renameTo(audio)) { "Could not save the converted track" }
            meta.writeText(JSONObject().put("title", title).put("artist", artist).toString())
            return MusicTrack(id, title, artist, audio, audio.length(), codec, runCatching { MusicBand.durationOfHeader(audio.inputStream().use { i -> ByteArray(12).also { i.read(it) } }) }.getOrDefault(0))
        } catch (e: Throwable) { tmp.delete(); audio.delete(); meta.delete(); throw e }
    }

    companion object { const val MAX_BYTES = 32L * 1024 * 1024 }
}

/** Native Google SBC encoder. Each instance retains its filter state across consecutive frames. */
internal class MusicEncoder : AutoCloseable {
    init { System.loadLibrary("fit3sbc") }
    private external fun create(): Long
    private external fun destroy(handle: Long)
    private external fun encode(handle: Long, samples: ShortArray): ByteArray?
    private var handle = create().also { check(it != 0L) { "Cannot create audio encoder" } }
    fun frame(samples: ShortArray): ByteArray = encode(handle, samples) ?: error("Could not encode audio")
    override fun close() { if (handle != 0L) { destroy(handle); handle = 0 } }
}

private fun fixedAscii(text: String, n: Int): ByteArray = MusicFormat.fixedAscii(text, n)

/** Decode with the system MP3 decoder, resample to 44.1 kHz stereo, encode frames and write F3SB (v1). */
internal fun convertMp3(context: Context, uri: Uri, output: File, title: String, artist: String, progress: (Int) -> Unit = {}) {
    RandomAccessFile(output, "rw").use { file ->
        file.setLength(0); file.write(ByteArray(80))
        MusicEncoder().use { encoder ->
            val converter = PcmToSbc(encoder::frame, file)
            decodeMp3(context, uri, progress) { l, r, rate -> converter.sample(l, r, rate) }
            converter.finish(); require(converter.frames > 0) { "The MP3 contains no audio" }
            file.seek(0); file.write(musicHeader(converter.frames, converter.frameLength, title, artist))
        }
    }
}

/** Decode with the system MP3 decoder, resample to 48 kHz stereo, encode Opus packets at [bitrate] (default 96 kbit/s) and write F3SB v2. */
internal fun convertMp3ToOpus(context: Context, uri: Uri, output: File, title: String, artist: String, bitrate: Int = MusicFormat.OPUS_BITRATE, progress: (Int) -> Unit = {}) {
    RandomAccessFile(output, "rw").use { file ->
        file.setLength(0); file.write(ByteArray(MusicFormat.HEADER))
        MusicOpusEncoder(bitrate).use { encoder ->
            val converter = PcmToOpus(encoder::frame, file)
            decodeMp3(context, uri, progress) { l, r, rate -> converter.sample(l, r, rate) }
            converter.finish(); require(converter.frames > 0) { "The MP3 contains no audio" }
            file.seek(0); file.write(opusMusicHeader(converter.frames, converter.packetMax, title, artist))
        }
    }
}

/** Decodes the first MP3 track with MediaCodec and passes every PCM sample as (left, right, sampleRate); mono is passed as left == right. */
internal fun decodeMp3(context: Context, uri: Uri, progress: (Int) -> Unit = {}, sink: (Short, Short, Int) -> Unit) {
    val extractor = MediaExtractor(); var codec: MediaCodec? = null
    try {
        extractor.setDataSource(context, uri, null)
        val track = (0 until extractor.trackCount).firstOrNull { extractor.getTrackFormat(it).getString(MediaFormat.KEY_MIME) == "audio/mpeg" }
            ?: throw IllegalArgumentException("Choose an MP3 audio file")
        extractor.selectTrack(track)
        val format = extractor.getTrackFormat(track)
        format.setInteger(MediaFormat.KEY_PCM_ENCODING, android.media.AudioFormat.ENCODING_PCM_16BIT)
        val decoder = MediaCodec.createDecoderByType("audio/mpeg"); codec = decoder
        decoder.configure(format, null, null, 0); decoder.start()
        var inputDone = false; var outputDone = false
        var sampleRate = format.getInteger(MediaFormat.KEY_SAMPLE_RATE); var channels = format.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
        val durationUs = if (format.containsKey(MediaFormat.KEY_DURATION)) format.getLong(MediaFormat.KEY_DURATION) else 0L
        var lastPercent = -1
        val info = MediaCodec.BufferInfo()
        while (!outputDone) {
            if (!inputDone) {
                val i = decoder.dequeueInputBuffer(10_000)
                if (i >= 0) {
                    val buffer = decoder.getInputBuffer(i) ?: error("Decoder input unavailable")
                    buffer.clear(); val n = extractor.readSampleData(buffer, 0)
                    if (n < 0) { decoder.queueInputBuffer(i, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM); inputDone = true }
                    else { decoder.queueInputBuffer(i, 0, n, extractor.sampleTime.coerceAtLeast(0), 0); extractor.advance() }
                }
            }
            when (val i = decoder.dequeueOutputBuffer(info, 10_000)) {
                MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                    val f = decoder.outputFormat; sampleRate = f.getInteger(MediaFormat.KEY_SAMPLE_RATE); channels = f.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
                    if (f.containsKey(MediaFormat.KEY_PCM_ENCODING)) require(f.getInteger(MediaFormat.KEY_PCM_ENCODING) == android.media.AudioFormat.ENCODING_PCM_16BIT) { "MP3 decoder returned an unsupported audio format" }
                    require(channels in 1..2 && sampleRate in 8_000..192_000) { "Unsupported MP3 channel count or sample rate" }
                }
                else -> if (i >= 0) {
                    val b = decoder.getOutputBuffer(i) ?: error("Decoder output unavailable")
                    b.position(info.offset); b.limit(info.offset + info.size); b.order(ByteOrder.nativeOrder())
                    require(info.size % (2 * channels) == 0) { "Incomplete audio samples" }
                    while (b.remaining() >= 2 * channels) {
                        val l = b.short; val r = if (channels == 2) b.short else l
                        sink(l, r, sampleRate)
                    }
                    outputDone = info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0
                    if (durationUs > 0) { val p = (info.presentationTimeUs * 100 / durationUs).toInt().coerceIn(0, 99); if (p != lastPercent) { lastPercent = p; progress(p) } }
                    decoder.releaseOutputBuffer(i, false)
                }
            }
        }
    } finally { try { codec?.stop() } catch (_: Exception) {} ; codec?.release(); extractor.release() }
}

internal fun musicHeader(frames: Int, frameLength: Int, title: String, artist: String): ByteArray {
    require(frames > 0 && frameLength == 83)
    val header = ByteBuffer.allocate(80).order(ByteOrder.LITTLE_ENDIAN)
    header.put("F3SB".toByteArray(Charsets.US_ASCII)); header.put(1); header.put(0xbd.toByte()); header.put(35); header.put(0)
    header.putInt(frames); header.putShort(frameLength.toShort()); header.putShort(0)
    header.put(fixedAscii(title, 32)); header.put(fixedAscii(artist, 32)); return header.array()
}

/** Linear interpolation, carrying source sample and phase across decoder buffer boundaries. */
internal class PcmToSbc(private val encode: (ShortArray) -> ByteArray, private val out: RandomAccessFile, private val maxBytes: Long = MusicLibrary.MAX_BYTES) {
    private val buffer = ShortArray(256); private var used = 0
    private var index = -1L; private var next = 0L; private var prevL = 0; private var prevR = 0; private var sourceRate = 0
    var frames = 0; private set
    var frameLength = 0; private set
    fun sample(left: Short, right: Short, rate: Int) {
        if (sourceRate == 0) sourceRate = rate
        require(sourceRate == rate) { "MP3 sample rate changed during decoding" }
        index++
        val l = left.toInt(); val r = right.toInt()
        if (index == 0L) { emit(l, r); next = rate.toLong() }
        else {
            while (next <= index * 44100L) {
                val fraction = next - (index - 1) * 44100L
                emit((prevL + (l - prevL) * fraction / 44100L).toInt(), (prevR + (r - prevR) * fraction / 44100L).toInt())
                next += rate
            }
        }
        prevL = l; prevR = r
    }
    private fun emit(l: Int, r: Int) {
        buffer[used++] = l.toShort(); buffer[used++] = r.toShort()
        if (used == buffer.size) flush()
    }
    private fun flush() {
        val frame = encode(buffer)
        require(frame.size >= 4 && (frame[0].toInt() and 255) == 0x9c && (frame[1].toInt() and 255) == 0xbd && (frame[2].toInt() and 255) == 35) { "Encoder returned an incompatible SBC frame" }
        if (frameLength == 0) frameLength = frame.size else check(frameLength == frame.size)
        require(80L + (frames + 1L) * frameLength <= maxBytes) { "This track is too long for a band music slot (32 MiB maximum)" }
        out.write(frame); frames++; used = 0
    }
    fun finish() { if (used > 0) { java.util.Arrays.fill(buffer, used, buffer.size, 0.toShort()); flush() } }
}
