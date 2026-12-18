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

    @Test fun stockFaceIsFoundBySettingText() {
        val setting = ByteArray(16) + "SM-R390_00022_256x402".toByteArray() + ByteArray(40)
        assertTrue(BandFace.stockMatches(setting, 22))
        assertFalse(BandFace.stockMatches(setting, 2))
        assertFalse(BandFace.stockMatches(setting, 106))
        assertTrue(BandFiles.readable("/nand/system/wf/wf1/preview.bin"))
    }

    @Test fun readsStockPreviewWhenTheInstalledFolderIsMissing() {
        val preview = le16(1) + le16(1) + le16(0x82) + le16(0) + le32(2) + le16(0x07E0)
        val band = MockBand(hashMapOf(BandFace.MANAGER to (le32(1) + le32(22) + ByteArray(20)),
            "/nand/system/wf/wf1/setting.bin" to ("SM-R390_00079_256x402".toByteArray()),
            "/nand/system/wf/wf2/setting.bin" to ("SM-R390_00022_256x402".toByteArray()),
            "/nand/system/wf/wf2/preview.bin" to preview))
        val (id, f) = BandFace.read(BandFiles(band.input, band.output) { })
        assertEquals(22, id); assertEquals(0xFF00FF00.toInt(), f.argb[0])
    }

    @Test fun photoFaceShowsTheStockAlbumPicture() {
        val preview = le16(1) + le16(1) + le16(0x82) + le16(0) + le32(2) + le16(0xF800)
        val band = MockBand(hashMapOf(BandFace.MANAGER to (le32(1) + le32(BandFace.ALBUM_ID) + ByteArray(20)),
            "/nand/system/wf/wf1/setting.bin" to ("SM-R390_00079_256x402".toByteArray()),
            "/nand/system/wf/album/preview.bin" to preview))
        val (id, f) = BandFace.read(BandFiles(band.input, band.output) { })
        assertEquals(BandFace.ALBUM_ID, id); assertEquals(0xFFFF0000.toInt(), f.argb[0])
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

    @Test fun previewIsReusedOnlyWhenCachedAndYoungerThanAWeek() {
        assertTrue(BandFace.previewStillValid(true, 0))
        assertTrue(BandFace.previewStillValid(true, BandFace.PREVIEW_MAX_AGE_MS - 1))
        assertFalse(BandFace.previewStillValid(true, BandFace.PREVIEW_MAX_AGE_MS))
        assertFalse(BandFace.previewStillValid(false, 0))                  // nothing cached
        assertFalse(BandFace.previewStillValid(true, -1))                  // clock went back
        assertTrue(BandFace.PREVIEW_MAX_AGE_MS > BandFace.MAX_AGE_MS)
    }

    @Test fun pruneKeepsTheNewestAndTheShownPicture() {
        val dir = java.nio.file.Files.createTempDirectory("faces").toFile()
        try {
            for (i in 1..25) java.io.File(dir, "%05d.png".format(i)).apply { writeText("x"); setLastModified(1_000_000L + i * 1000L) }
            BandFace.prune(dir, 20, shownId = 1)       // the oldest, but shown
            val left = dir.listFiles()!!.map { it.name }.toSet()
            assertEquals(20, left.size)
            assertTrue("00001.png" in left); assertTrue("00025.png" in left)
            assertFalse("00002.png" in left); assertFalse("00006.png" in left); assertTrue("00007.png" in left)
        } finally { dir.deleteRecursively() }
    }
}
