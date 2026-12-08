package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BandSpaceTest {
    private fun p(t: String) = BandSpace.parse(t.toByteArray(Charsets.US_ASCII))

    @Test fun parsesTheProbeFile() {
        val m = p("SP1 1\nuser 104282240 127967232\nnand 10170160 127967232\n")!!
        assertEquals(1, m.part)
        assertEquals(104282240L, m.user!!.free); assertEquals(127967232L, m.nand!!.total)
        assertEquals(0.185, m.user!!.fraction, 0.001); assertEquals(0.92, m.nand!!.fraction, 0.001)
        assertFalse(m.user!!.full); assertTrue(m.nand!!.full)
    }

    @Test fun aMissingDeviceIsNullNotZero() {
        assertNotNull(p("SP1 1\nuser 104282240 127967232\nnand 10170160 127967232\napps 183264 7\n"))   // with the apps line
        val m = p("SP1 0\nuser -1 -1\nnand 5 10\n")!!
        assertNull(m.user); assertEquals(BandSpace.Device(5, 10), m.nand)
        assertNull(p("SP1 0\nuser -1 -1\nnand -1 -1\n")!!.nand)
    }

    @Test fun anythingElseIsRejected() {
        assertNull(BandSpace.parse(null))
        listOf("", "SP2 1\nuser 1 2\nnand 1 2\n", "SP1 1\nuser 1 2\n", "SP1 1\nnand 1 2\nuser 1 2\n", "SP1 x\nuser 1 2\nnand 1 2\n", "SP1 1\nuser 3 2\nnand 1 2\n",
            "SP1 1\nuser -1 5\nnand 1 2\n", "SP1 1\nuser 1 0\nnand 1 2\n", "SP1 1\nuser 1 2 3\nnand 1 2\n", "SP1 300\nuser 1 2\nnand 1 2\n", "SP1 1\nuser 1 2\nnand 1 2\nmore\n", "SP1 1\nuser 1 2\nnand 1 2\napps -1 2\n", "SP1 1\nuser 1 2\nnand 1 2\napps 5 17\n", "SP1 1\nuser 1 2\nnand 1 2\napps 5 2\nmore\n").forEach {
            assertNull(it, p(it))
        }
        assertNull(BandSpace.parse(ByteArray(BandSpace.MAX + 1) { 'a'.code.toByte() }))
        assertNull(BandSpace.parse(byteArrayOf(0x53, 0x50, 0x31, 0, 0x0a)))
    }

    @Test fun redOnlyAboveNinetyPercent() {
        assertEquals(BandSpace.Level.OK, BandSpace.level(0.0)); assertEquals(BandSpace.Level.OK, BandSpace.level(0.9))
        assertEquals(BandSpace.Level.FULL, BandSpace.level(0.9001)); assertEquals(BandSpace.Level.FULL, BandSpace.level(1.0))
        assertTrue(BandSpace.Device(0, 100).full); assertFalse(BandSpace.Device(10, 100).full); assertTrue(BandSpace.Device(9, 100).full)
    }

    @Test fun sizesAndPercent() {
        assertEquals("99.4 MiB", BandSpace.size(104282240)); assertEquals("19.2 KB", BandSpace.size(19666)); assertEquals("512 B", BandSpace.size(512)); assertEquals("9.6 MiB", BandSpace.size(10170160)); assertEquals("1.0 MiB", BandSpace.size(1048576)); assertEquals("1023.9 KB", BandSpace.size(1048575))
        assertEquals("92.0%", BandSpace.percent(0.92)); assertEquals("92.0%", BandSpace.percent(BandSpace.Device(10170160, 127967232).fraction)); assertEquals("99.9%", BandSpace.percent(0.9999)); assertEquals("100.0%", BandSpace.percent(1.0)); assertEquals("0.0%", BandSpace.percent(0.0))
    }
}
