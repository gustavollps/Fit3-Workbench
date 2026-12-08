package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BandFaceTest {
    private fun le16(v: Int) = byteArrayOf(v.toByte(), (v shr 8).toByte())
    private fun le32(v: Int) = le16(v and 0xFFFF) + le16(v ushr 16)

    @Test fun currentIdFromTheManagerHeader() {
        // measured header of the user's band: 7 faces, current 106
        assertEquals(106, BandFace.currentId(le32(7) + le32(106) + le32(106)))
        assertNull(BandFace.currentId(le32(7)))
        assertNull(BandFace.currentId(le32(7) + le32(0)))
        assertNull(BandFace.currentId(le32(7) + le32(0x7fffffff)))
    }

    @Test fun previewPathIsFivePaddedDigits() {
        assertEquals("/user/wf/SM-R390_00106_256x402/preview.bin", BandFace.previewPath(106))
        assertEquals("/user/wf/SM-R390_00022_256x402/preview.bin", BandFace.previewPath(22))
        assertTrue(BandFiles.readable(BandFace.previewPath(106)))
    }

    @Test fun decodesRgb565FirstFrameAndIgnoresLaterOnes() {
        val px = le16(0xF800) + le16(0x07E0) + le16(0x001F) + le16(0xFFFF)   // red, green, blue, white
        val frame = le16(2) + le16(2) + le16(0x82) + le16(0) + le32(px.size) + px
        val f = BandFace.decodeFirst(frame + frame)
        assertEquals(2, f.width); assertEquals(2, f.height)
        assertEquals(0xFFFF0000.toInt(), f.argb[0]); assertEquals(0xFF00FF00.toInt(), f.argb[1])
        assertEquals(0xFF0000FF.toInt(), f.argb[2]); assertEquals(0xFFFFFFFF.toInt(), f.argb[3])
    }

    @Test fun rejectsMalformedPreviews() {
        assertThrows(IllegalArgumentException::class.java) { BandFace.decodeFirst(ByteArray(5)) }
        assertThrows(IllegalArgumentException::class.java) { BandFace.decodeFirst(le16(2) + le16(2) + le16(0x82) + le16(0) + le32(8) + ByteArray(4)) }   // truncated
        assertThrows(IllegalArgumentException::class.java) { BandFace.decodeFirst(le16(2) + le16(2) + le16(0x55) + le16(0) + le32(8) + ByteArray(8)) }   // unknown format
        assertThrows(IllegalArgumentException::class.java) { BandFace.decodeFirst(le16(0) + le16(2) + le16(0x82) + le16(0) + le32(0)) }
    }

    @Test fun readsManagerThenPreviewInOneSession() {
        val px = le16(0xF800)
        val preview = le16(1) + le16(1) + le16(0x82) + le16(0) + le32(2) + px
        val band = MockBand(hashMapOf(BandFace.MANAGER to (le32(7) + le32(106) + ByteArray(20)), BandFace.previewPath(106) to preview))
        val (id, f) = BandFace.read(BandFiles(band.input, band.output) { })
        assertEquals(106, id); assertEquals(0xFFFF0000.toInt(), f.argb[0])
    }

    @Test fun managerByteDoesNotOverrideTheFirstPreview() {
        val one = le16(1) + le16(1) + le16(0x82) + le16(0) + le32(2)
        val file = one + le16(0xF800) + one + le16(0x07E0) + one + le16(0x001F)
        val manager = le32(7) + le32(106) + le32(106) + byteArrayOf(0, 0, 1, 0x31)
        val band = MockBand(hashMapOf(BandFace.MANAGER to manager, BandFace.previewPath(106) to file))
        val (_, frame) = BandFace.read(BandFiles(band.input, band.output) { })
        assertEquals(0xFFFF0000.toInt(), frame.argb[0])
    }

    @Test fun previewIsReusedOnlyForTheSameFaceFromThisVersionYoungerThanAWeek() {
        val day = 24L * 3600 * 1000
        assertTrue(BandFace.previewStillValid(106, 106, "2", 0))
        assertTrue(BandFace.previewStillValid(106, 106, "2", BandFace.PREVIEW_MAX_AGE_MS - 1))
        assertFalse(BandFace.previewStillValid(106, 106, "2", BandFace.PREVIEW_MAX_AGE_MS))
        assertFalse(BandFace.previewStillValid(106, 106, "2", 8 * day))
        assertFalse(BandFace.previewStillValid(106, 22, "2", day))          // another face
        assertFalse(BandFace.previewStillValid(null, 106, "2", day))        // nothing cached
        assertFalse(BandFace.previewStillValid(106, 106, "1", day))         // picture made by an older decoder
        assertFalse(BandFace.previewStillValid(106, 106, null, day))
        assertFalse(BandFace.previewStillValid(106, 106, "2", -1))          // clock went back / file missing (lastModified 0 gives a huge age, a negative one is not trusted)
        assertTrue(BandFace.PREVIEW_MAX_AGE_MS > BandFace.MAX_AGE_MS)
    }
}
