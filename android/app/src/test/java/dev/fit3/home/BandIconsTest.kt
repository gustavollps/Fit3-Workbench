package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BandIconsTest {
    @Test fun decodesPaletteAndNibbles() {
        val f = ByteArray(64 + 2112)
        "F3X1".toByteArray().copyInto(f)
        // palette entry 1 = B 10, G 20, R 30, A 255; entry 2 = transparent
        f[64 + 4] = 10; f[64 + 5] = 20; f[64 + 6] = 30; f[64 + 7] = 0xFF.toByte()
        f[64 + 64] = 0x12                                              // pixel 0 -> entry 1, pixel 1 -> entry 2
        val px = BandIcons.argb(f)!!
        assertEquals(4096, px.size)
        assertEquals(0xFF1E140A.toInt(), px[0]); assertEquals(0, px[1]); assertEquals(0, px[2])
    }

    @Test fun rejectsAnythingThatIsNotAnF3x() {
        assertNull(BandIcons.argb(ByteArray(10)))
        assertNull(BandIcons.argb(ByteArray(64 + 2112)))
        assertNull(BandIcons.argb("F3X1".toByteArray() + ByteArray(100)))
    }

    @Test fun iconBlockAloneGivesTheSameArgbAsTheWholeFile() {
        val f = f3xFile("Counter")
        val block = f.copyOfRange(64, 64 + 2112)
        assertArrayEquals(BandIcons.argb(f), BandIcons.argbOfIcon(block))
        assertNull(BandIcons.argbOfIcon(ByteArray(2111)))
    }

    @Test fun decodesARealAppFile() {
        val px = BandIcons.argb(f3xFile("Counter"))
        assertNotNull(px); assertEquals(4096, px!!.size)
    }
}
