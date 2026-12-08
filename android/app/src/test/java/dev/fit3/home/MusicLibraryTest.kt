package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder

class MusicLibraryTest {
    private fun fakeFrame(): ByteArray = ByteArray(83).apply { this[0] = 0x9c.toByte(); this[1] = 0xbd.toByte(); this[2] = 35 }

    @Test fun resamplesStereoAndPadsOnlyTheFinalFrame() {
        val path = File.createTempFile("music", ".bin")
        try {
            val samples = mutableListOf<Short>()
            RandomAccessFile(path, "rw").use { f ->
                val writer = PcmToSbc({ frame -> samples.addAll(frame.toList()); fakeFrame() }, f)
                repeat(48_000) { writer.sample(1234, -2345, 48_000) }
                writer.finish()
                assertEquals(345, writer.frames); assertEquals(83, writer.frameLength)
            }
            assertEquals(345 * 256, samples.size)
            repeat(44_100) { i -> assertEquals(1234, samples[i * 2].toInt()); assertEquals(-2345, samples[i * 2 + 1].toInt()) }
            assertTrue(samples.drop(44_100 * 2).all { it.toInt() == 0 })
        } finally { path.delete() }
    }

    @Test fun headerUsesLittleEndianCountsAndFixedFields() {
        val b = musicHeader(345, 83, "Track", "Artist")
        assertEquals("F3SB", String(b.copyOfRange(0, 4), Charsets.US_ASCII))
        assertEquals(0xbd, b[5].toInt() and 255); assertEquals(35, b[6].toInt())
        assertEquals(345, ByteBuffer.wrap(b, 8, 4).order(ByteOrder.LITTLE_ENDIAN).int)
        assertEquals(83, ByteBuffer.wrap(b, 12, 2).order(ByteOrder.LITTLE_ENDIAN).short.toInt())
        assertEquals("Track", String(b.copyOfRange(16, 21))); assertEquals("Artist", String(b.copyOfRange(48, 54)))
    }

    @Test fun rejectsOversizeWithoutWritingExtraFrame() {
        val path = File.createTempFile("music", ".bin")
        try {
            RandomAccessFile(path, "rw").use { f ->
                val writer = PcmToSbc({ fakeFrame() }, f, 80 + 83)
                repeat(128) { writer.sample(1, 1, 44_100) }
                val e = try { repeat(128) { writer.sample(1, 1, 44_100) }; null } catch (e: IllegalArgumentException) { e }
                assertNotNull(e); assertTrue(e!!.message!!.contains("too long")); assertEquals(83, f.length())
            }
        } finally { path.delete() }
    }
}
