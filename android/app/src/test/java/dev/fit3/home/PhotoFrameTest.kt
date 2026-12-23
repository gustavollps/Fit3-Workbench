package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

class PhotoFrameTest {
    @Test fun landscapeIsTurnedAndFillsTheWidth() {
        assertEquals(PhotoFrame.Fit(true, 512, 683), PhotoFrame.fit(4000, 3000, size = PhotoFrame.SIZE_LARGE))      // the fit box is twice the screen per side
        assertEquals(PhotoFrame.Fit(false, 512, 683), PhotoFrame.fit(3000, 4000, size = PhotoFrame.SIZE_LARGE))
        assertEquals(PhotoFrame.Fit(false, 512, 512), PhotoFrame.fit(1000, 1000, size = PhotoFrame.SIZE_LARGE))     // square: not turned
        assertEquals(PhotoFrame.Fit(false, 202, 804), PhotoFrame.fit(1000, 3980, size = PhotoFrame.SIZE_LARGE))     // taller than the box: fills the height
        assertEquals(PhotoFrame.Fit(true, 512, 804), PhotoFrame.fit(402, 256, size = PhotoFrame.SIZE_LARGE))        // the screen's own aspect, small: scaled up
        assertEquals(PhotoFrame.Fit(true, 1, 804), PhotoFrame.fit(100_000, 10, size = PhotoFrame.SIZE_LARGE))       // never 0 wide
    }

    @Test fun smallBoxIsAQuarterOfTheLargeOne() {
        assertEquals(PhotoFrame.Fit(true, 128, 171), PhotoFrame.fit(4000, 3000, PhotoFrame.SIZE_SMALL))
        assertEquals(PhotoFrame.Fit(false, 128, 171), PhotoFrame.fit(3000, 4000, PhotoFrame.SIZE_SMALL))
        assertEquals(PhotoFrame.Fit(false, 51, 201), PhotoFrame.fit(1000, 3980, PhotoFrame.SIZE_SMALL))
        assertEquals(128, PhotoFrame.boxW(PhotoFrame.SIZE_SMALL)); assertEquals(201, PhotoFrame.boxH(PhotoFrame.SIZE_SMALL))
    }
    @Test fun normalBoxIsHalfTheLargeOne() {
        assertEquals(PhotoFrame.Fit(true, 256, 341), PhotoFrame.fit(4000, 3000))      // default = normal
        assertEquals(PhotoFrame.Fit(false, 256, 341), PhotoFrame.fit(3000, 4000, size = PhotoFrame.SIZE_NORMAL))
        assertEquals(PhotoFrame.Fit(false, 101, 402), PhotoFrame.fit(1000, 3980))
        assertEquals(PhotoFrame.Fit(true, 256, 402), PhotoFrame.fit(402, 256))
        assertEquals(PhotoFrame.Fit(true, 512, 683), PhotoFrame.fit(4000, 3000, size = PhotoFrame.SIZE_LARGE))
    }

    @Test fun rotateClockwise() {
        // 3 x 2:  a b c        2 x 3:  d a
        //         d e f                e b
        //                              f c
        val r = PhotoFrame.rotateCw(intArrayOf(1, 2, 3, 4, 5, 6), 3, 2)
        assertArrayEquals(intArrayOf(4, 1, 5, 2, 6, 3), r)
    }

    @Test fun fewColoursMapExactly() {
        val cols = intArrayOf(0xff0000, 0x00ff00, 0x0000ff, 0xffffff, 0x000000).map { it or (0xff shl 24) }
        val px = IntArray(40 * 30) { cols[(it / 7) % cols.size] }
        val q = PhotoFrame.quantize(px, 40, 30)
        for (i in px.indices) {
            val p = px[i]; val c = q.palette[q.indices[i].toInt() and 255]
            assertEquals(PhotoFrame.rgb565(p shr 16 and 255, p shr 8 and 255, p and 255), c)
        }
    }

    @Test fun gradientDithersCloseToTheSource() {
        val w = PhotoFrame.W; val h = PhotoFrame.H
        val px = IntArray(w * h) { val x = it % w; val y = it / w; (0xff shl 24) or ((x * 255 / (w - 1)) shl 16) or ((y * 255 / (h - 1)) shl 8) or ((x + y) / 6 and 255) }
        val q = PhotoFrame.quantize(px, w, h)
        assertTrue(q.palette.toSet().size > 200)
        // Averaged over 16 x 16 blocks (8 x 8 screen pixels: the band shows the picture 2x2-averaged) it stays within a few levels of the source.
        val n = 16; val bad = ArrayList<String>()
        for (by in 0 until h / n) for (bx in 0 until w / n) {
            var sr = 0; var dr = 0
            for (y in by * n until by * n + n) for (x in bx * n until bx * n + n) {
                sr += px[y * w + x] shr 8 and 255
                val c = q.palette[q.indices[y * w + x].toInt() and 255]; dr += (c shr 5 and 63).let { (it shl 2) or (it shr 4) }
            }
            val err = Math.abs(sr - dr) / (n * n); assertTrue("block $bx,$by: $err levels", err <= 12); if (err > 6) bad.add("$bx,$by:$err")
        }
        // At 512 x 804 a few blocks at the top edge (green near 0, where the median-cut boxes average away the extreme) reach 7 to 10 levels.
        assertTrue("more than 1% of blocks over 6 levels: ${bad.size} ${bad.take(20)}", bad.size * 100 <= (h / n) * (w / n))
    }

    @Test fun jpegLayoutAndPaletteLutMatchTheBand() {
        val palette = IntArray(256) { if (it == 1) 0xffff else 0 }
        val jpeg = byteArrayOf(0xff.toByte(), 0xd8.toByte(), 1, 2, 0xff.toByte(), 0xd9.toByte())
        val b = PhotoFrame.encodeJpeg(7, PhotoFrame.FLAG_ROTATED, 3, 4, palette, jpeg)
        val bb = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals("PHJ1", String(b, 0, 4, Charsets.US_ASCII))
        assertEquals(7, b[4].toInt()); assertEquals(PhotoFrame.FLAG_ROTATED, b[5].toInt())
        assertEquals(3, bb.getShort(6).toInt()); assertEquals(4, bb.getShort(8).toInt()); assertEquals(0, bb.getShort(10).toInt())
        assertEquals(jpeg.size, bb.getInt(12))
        assertEquals(PhotoFrame.JPEG_HEADER + PhotoFrame.PALETTE_BYTES + PhotoFrame.LUT_BYTES + jpeg.size, b.size)
        assertEquals(CRC32().apply { update(b, PhotoFrame.JPEG_HEADER, b.size - PhotoFrame.JPEG_HEADER) }.value.toInt(), bb.getInt(16))
        assertEquals(0, b[PhotoFrame.JPEG_HEADER + PhotoFrame.PALETTE_BYTES].toInt())
        assertEquals(1, b[PhotoFrame.JPEG_HEADER + PhotoFrame.PALETTE_BYTES + 4095].toInt())
        assertArrayEquals(jpeg, b.copyOfRange(b.size - jpeg.size, b.size))
    }

    @Test fun jpegQualityFallsBackWithinCap() {
        val attempted = mutableListOf<Int>()
        fun jpeg(n: Int) = ByteArray(n).apply { this[0] = 0xff.toByte(); this[1] = 0xd8.toByte(); this[n-2] = 0xff.toByte(); this[n-1] = 0xd9.toByte() }
        val out = PhotoFrame.boundedJpeg { q -> attempted += q; jpeg(if (q == 75) PhotoFrame.JPEG_MAX_BYTES + 1 else 32) }
        assertEquals(listOf(75, 65), attempted); assertEquals(32, out.size)
        val chosen = mutableListOf<Int>()
        PhotoFrame.boundedJpeg(100) { q -> chosen += q; jpeg(if (q > 85) PhotoFrame.JPEG_MAX_BYTES + 1 else 32) }
        assertEquals(listOf(100, 90, 80), chosen)
        val low = mutableListOf<Int>()
        PhotoFrame.boundedJpeg(5) { q -> low += q; jpeg(if (q > 0) PhotoFrame.JPEG_MAX_BYTES + 1 else 32) }
        assertEquals(listOf(5, 0), low)
        assertThrows(IllegalArgumentException::class.java) { PhotoFrame.boundedJpeg { jpeg(PhotoFrame.JPEG_MAX_BYTES + 1) } }
        assertThrows(IllegalArgumentException::class.java) { PhotoFrame.boundedJpeg { byteArrayOf(1, 2, 3, 4) } }
        assertThrows(IllegalArgumentException::class.java) { PhotoFrame.encodeJpeg(1, 0, 1, 1, IntArray(256), jpeg(PhotoFrame.JPEG_MAX_BYTES + 1)) }
    }

    @Test fun statusRecord() {
        assertArrayEquals(byteArrayOf('P'.code.toByte(), 'S'.code.toByte(), 'T'.code.toByte(), '1'.code.toByte(), 9, 2, 0, 0), PhotoFrame.status(9, PhotoFrame.Code.NO_PHOTO))
        assertArrayEquals(byteArrayOf('P'.code.toByte(), 'S'.code.toByte(), 'T'.code.toByte(), '1'.code.toByte(), 9, 0, 4, 6), PhotoFrame.status(9, PhotoFrame.Code.OK, 4, 6))
        assertEquals("/user/appdata/photo/photo0.bin", PhotoFrame.path(0)); assertEquals("/user/appdata/photo/photo9.bin", PhotoFrame.path(9))
        assertEquals(8, PhotoFrame.status(9, PhotoFrame.Code.SAME)[5].toInt())     // watch/photofile.h PF_SAME
        assertEquals(7, PhotoFrame.status(9, PhotoFrame.Code.NOT_NEW)[5].toInt())     // watch/photofile.h PF_E_NOT_NEW
        assertEquals(1, PhotoFrame.nextSeq(255)); assertEquals(1, PhotoFrame.nextSeq(0))
        val messageTime = 1_797_135_662_000L
        val wa = PhotoFrame.whatsAppStatus(9, PhotoFrame.Code.NO_PHOTO, 4, 6, messageTime)
        assertEquals("/user/appdata/whatsapp/waphotost.bin", PhotoFrame.WHATSAPP_STATUS_PATH)
        assertEquals("/user/appdata/whatsapp/waphoto.bin", PhotoFrame.WHATSAPP_PHOTO_PATH)
        assertEquals(16, wa.size)
        assertArrayEquals(PhotoFrame.status(9, PhotoFrame.Code.NO_PHOTO, 4, 6), wa.copyOfRange(0, 8))
        assertEquals(messageTime, ByteBuffer.wrap(wa).order(ByteOrder.LITTLE_ENDIAN).getLong(8))
        assertThrows(IllegalArgumentException::class.java) { PhotoFrame.whatsAppStatus(9, PhotoFrame.Code.OK, 0, 0, 0) }
    }

    @Test fun replyTextIsExact() {
        assertEquals(1_797_135_662_000L, Notifications.whatsAppPhotoTime("WA PHOTO 1797135662000"))
        assertEquals(Notifications.WhatsAppPhotoRequest(123, 0x12345678, 0xabcdef01), Notifications.whatsAppPhotoRequest("WA PHOTO 123 12345678 abcdef01"))
        assertNull(Notifications.whatsAppPhotoRequest("WA PHOTO 123 12345678 zbcdef01"))
        assertNull(Notifications.whatsAppPhotoTime("WA PHOTO 0")); assertNull(Notifications.whatsAppPhotoTime("WA PHOTO -1"))
        assertNull(Notifications.whatsAppPhotoTime("WA PHOTO 1 2")); assertNull(Notifications.whatsAppPhotoTime("WA PHOTO 9223372036854775808"))
        assertNull(Notifications.whatsAppPhotoTime("WA PHOTO ")); assertNull(Notifications.whatsAppPhotoTime("WA PHOTO 1\n"))
        assertTrue(Notifications.isPhoto("PHOTO")); assertFalse(Notifications.isPhoto("photo")); assertFalse(Notifications.isPhoto("PHOTO "))
        assertTrue(Notifications.isPhotoNew("PHOTO NEW")); assertFalse(Notifications.isPhoto("PHOTO NEW")); assertFalse(Notifications.isPhotoNew("PHOTO"))
        assertTrue(Notifications.isPhoto("PHOTO 0")); assertTrue(Notifications.isPhoto("PHOTO 2")); assertFalse(Notifications.isPhoto("PHOTO 3")); assertFalse(Notifications.isPhoto("PHOTO 12")); assertFalse(Notifications.isPhoto("PHOTO NEW 1"))
        assertTrue(Notifications.isPhotoNew("PHOTO NEW 1")); assertFalse(Notifications.isPhotoNew("PHOTO 1")); assertFalse(Notifications.isPhotoNew("PHOTO NEW 9"))
        // the warm-link notices are not requests, and the heartbeat grace spans two and a half beats
        assertFalse(Notifications.isPhoto(Notifications.PHOTO_OPEN)); assertFalse(Notifications.isPhotoNew(Notifications.PHOTO_CLOSE))
        assertTrue(PhotoWarm.fresh(100_000, 0)); assertFalse(PhotoWarm.fresh(150_000, 0)); assertTrue(PhotoWarm.fresh(10, 10))
        assertEquals(0, Notifications.photoSize("PHOTO 0")); assertEquals(2, Notifications.photoSize("PHOTO NEW 2")); assertNull(Notifications.photoSize("PHOTO")); assertNull(Notifications.photoSize("PHOTO NEW")); assertNull(Notifications.photoSize("PHOTO 7"))
    }

    @Test fun newPictureIsJudgedByDateTakenThenDateAdded() {
        val since = 1_700_000_000_500L
        assertTrue(PhotoFrame.isNew(since, 0, since)); assertFalse(PhotoFrame.isNew(since - 1, 1_800_000_000, since))   // DATE_TAKEN decides when known
        assertTrue(PhotoFrame.isNew(0, 1_700_000_000, since))       // DATE_ADDED is whole seconds: the same second counts
        assertFalse(PhotoFrame.isNew(0, 1_699_999_999, since))
    }

    /** A photo-like picture at the full fit box (512 x 804, about 412k pixels, many colours): median cut and dithering must stay quick. */
    @Test fun quantizeFullBoxTime() {
        val w = PhotoFrame.W; val h = PhotoFrame.H; var seed = 12345
        val px = IntArray(w * h) {
            seed = seed * 1103515245 + 12345; val n = (seed ushr 16 and 31) - 16
            val x = it % w; val y = it / w
            (0xff shl 24) or (((x * 255 / (w - 1)) + n).coerceIn(0, 255) shl 16) or (((y * 255 / (h - 1)) + n).coerceIn(0, 255) shl 8) or (((x xor y) and 255) + n).coerceIn(0, 255)
        }
        PhotoFrame.quantize(px, w, h)                                 // warm-up (JIT)
        val t0 = System.nanoTime(); val q = PhotoFrame.quantize(px, w, h); val ms = (System.nanoTime() - t0) / 1_000_000
        println("PhotoFrame.quantize 512 x 804: $ms ms")
        assertTrue(q.palette.toSet().size > 200); assertEquals(w * h, q.indices.size)
        assertTrue("quantize took $ms ms", ms < 10_000)
    }
}
