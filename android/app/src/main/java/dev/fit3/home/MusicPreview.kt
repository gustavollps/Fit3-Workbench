package dev.fit3.home

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.Handler
import android.os.Looper
import java.io.DataInputStream
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean

/** Plays the actual stored Opus packets locally, independently of transfers. */
internal class MusicPreview(private val finished: (String, String?) -> Unit) {
    private val main = Handler(Looper.getMainLooper())
    private var current: Session? = null
    val playingId: String? get() = current?.id

    private class Session(val id: String) { val cancelled = AtomicBoolean(false) }
    private class Decoder : AutoCloseable {
        init { System.loadLibrary("fit3opus") }
        private external fun create(): Long
        private external fun destroy(handle: Long)
        private external fun decode(handle: Long, packet: ByteArray): ShortArray?
        private val handle = create().also { check(it != 0L) { "Could not start Opus decoder" } }
        fun frame(packet: ByteArray) = decode(handle, packet) ?: error("Could not decode this track")
        override fun close() = destroy(handle)
    }

    fun stop() { current?.cancelled?.set(true); current = null }

    fun play(id: String, file: File) {
        stop()
        val session = Session(id); current = session
        Thread {
            val error = try { playFile(file, session); null } catch (e: Exception) { e.message ?: "Could not play this track" }
            main.post {
                if (current === session) { current = null; finished(id, error) }
            }
        }.start()
    }

    private fun playFile(file: File, session: Session) {
        DataInputStream(file.inputStream().buffered()).use { input ->
            val header = ByteArray(MusicFormat.HEADER); input.readFully(header)
            fun u16(p: Int) = (header[p].toInt() and 255) or ((header[p + 1].toInt() and 255) shl 8)
            val count = (0..3).fold(0L) { n, i -> n or ((header[8 + i].toLong() and 255) shl (8 * i)) }
            val max = u16(12); var skip = u16(14)
            require(header.copyOfRange(0, 4).contentEquals("F3SB".toByteArray()) && header[4].toInt() == 2 && header[7].toInt() == 1 &&
                count in 1..((file.length() - MusicFormat.HEADER) / 3) && max in 2..MusicFormat.OPUS_PKT_MAX && skip < MusicFormat.OPUS_FRAME) { "Invalid Opus track" }
            val min = AudioTrack.getMinBufferSize(48_000, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT)
            check(min > 0) { "Audio playback is unavailable" }
            val audio = AudioTrack.Builder().setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                .setAudioFormat(AudioFormat.Builder().setSampleRate(48_000).setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                .setBufferSizeInBytes(maxOf(min, 960 * 4 * 2)).setTransferMode(AudioTrack.MODE_STREAM).build()
            try {
                check(audio.state == AudioTrack.STATE_INITIALIZED) { "Audio playback is unavailable" }
                Decoder().use { decoder ->
                    audio.play(); var written = 0L
                    for (i in 0 until count) {
                        if (session.cancelled.get()) return
                        val n = input.readUnsignedByte() or (input.readUnsignedByte() shl 8)
                        require(n in 2..max) { "Invalid Opus packet" }
                        val packet = ByteArray(n); input.readFully(packet)
                        require((packet[0].toInt() and 255) == MusicFormat.OPUS_TOC) { "Invalid Opus packet" }
                        val samples = decoder.frame(packet); var offset = skip * 2; skip = 0
                        while (offset < samples.size && !session.cancelled.get()) {
                            val nwrite = audio.write(samples, offset, samples.size - offset, AudioTrack.WRITE_BLOCKING)
                            check(nwrite > 0) { "Audio playback failed" }; offset += nwrite; written += nwrite / 2
                        }
                    }
                    while (!session.cancelled.get() && (audio.playbackHeadPosition.toLong() and 0xffffffffL) < written) Thread.sleep(20)
                }
            } finally { runCatching { audio.stop() }; audio.release() }
        }
    }
}
