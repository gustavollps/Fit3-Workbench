package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BleFrameParserTest {
    private fun frame(body: ByteArray): ByteArray {
        val crc = BleFrameParser.crc16(body)
        val p = byteArrayOf((body.size shr 8).toByte(), body.size.toByte()); val c = BleFrameParser.crc16(p)
        val prefix = p + byteArrayOf((c shr 8).toByte(), c.toByte())
        return prefix + body + byteArrayOf((crc shr 8).toByte(), crc.toByte())
    }
    private fun replyMsg(seq: Long, text: String) =
        byteArrayOf(0x8A.toByte(), 2, 1) + ByteArray(4) { (seq shr (8 * it)).toByte() } + byteArrayOf(0x0A, text.length.toByte()) + text.toByteArray()
    private fun single(msg: ByteArray, svc: Int = 7, id: Int = 0x21) = frame(byteArrayOf(0, id.toByte(), svc.toByte(), svc.toByte()) + msg)

    /** Bytes measured on a test phone, 2026-12-21: the band's home_controls frame for command id BF, device 06. */
    @Test fun measuredBandFrame() {
        val raw = "00170e40004007078a0201feffffff0a0a46334331 3a42463a30366032".replace(" ", "").chunked(2).map { it.toInt(16).toByte() }.toByteArray()
        val f = BleFrameParser().feed(raw).single()
        assertEquals(7, f.assembledService)
        val r = BleFrameParser.decodeReply(f.assembled!!)!!
        assertEquals(0xFFFFFFFEL, r.seq); assertEquals("F3C1:BF:06", r.text)
    }

    @Test fun crcCheckValue() = assertEquals(0xBB3D, BleFrameParser.crc16("123456789".toByteArray()))

    @Test fun reservedFrames() {
        for ((seq, text) in listOf(0xFFFFFFFEL to "F3P:00:FE", 0xFFFFFFFDL to "F3P:00:FD")) {
            val fr = BleFrameParser().feed(single(replyMsg(seq, text))).single()
            assertEquals(7, fr.assembledService)
            val r = BleFrameParser.decodeReply(fr.assembled!!)!!
            assertEquals(seq, r.seq); assertEquals(text, r.text); assertTrue(r.reserved)
        }
    }

    @Test fun nonReservedSeqIsUnsigned() {
        val r = BleFrameParser.decodeReply(replyMsg(5, "x"))!!
        assertEquals(5L, r.seq); assertFalse(r.reserved)
        assertNull(BleFrameParser.decodeReply(byteArrayOf(1, 2, 3)))
    }

    @Test fun splitAcrossNotifications() {
        val f = single(replyMsg(0xFFFFFFFEL, "F3P:00:FE")); val p = BleFrameParser()
        var got = p.feed(f.copyOfRange(0, 3)) + p.feed(f.copyOfRange(3, 9))
        assertTrue(got.isEmpty())
        got = p.feed(f.copyOfRange(9, f.size))
        assertEquals(1, got.size)
        assertEquals(0xFFFFFFFEL, BleFrameParser.decodeReply(got[0].assembled!!)!!.seq)
    }

    @Test fun groupedNotification() {
        val out = BleFrameParser().feed(single(replyMsg(0xFFFFFFFEL, "a")) + single(replyMsg(0xFFFFFFFDL, "b"), id = 0x22))
        assertEquals(listOf(0xFFFFFFFEL, 0xFFFFFFFDL), out.map { BleFrameParser.decodeReply(it.assembled!!)!!.seq })
    }

    @Test fun garbageResync() {
        val p = BleFrameParser()
        val junk = byteArrayOf(0x05, 0x05, 0x33, 0x44, 0x7F, 0x00, 0x01)
        val out = p.feed(junk + single(replyMsg(0xFFFFFFFDL, "F3P:00:FD")) + byteArrayOf(0x09))
        assertEquals(1, out.size)
        assertEquals(0xFFFFFFFDL, BleFrameParser.decodeReply(out[0].assembled!!)!!.seq)
        assertTrue(p.garbageBytes > 0)
    }

    @Test fun commandFrameWholeAndSplit() {
        val f = single(replyMsg(0xFFFFFFFEL, "F3C1:0A:07"))
        val whole = BleFrameParser().feed(f).single()
        val r = BleFrameParser.decodeReply(whole.assembled!!)!!
        assertTrue(r.reserved); assertEquals(BleCommands.RESERVED_SEQ, r.seq)
        assertEquals(10, r.text.length)
        assertEquals(0x0A, BleCommands.parse(r.text)!!.id)
        val p = BleFrameParser()
        assertTrue(p.feed(f.copyOfRange(0, 5)).isEmpty())
        assertTrue(p.feed(f.copyOfRange(5, f.size - 1)).isEmpty())
        val split = p.feed(f.copyOfRange(f.size - 1, f.size)).single()
        assertEquals("F3C1:0A:07", BleFrameParser.decodeReply(split.assembled!!)!!.text)
    }

    @Test fun longPrefixAndFragments() {
        val big = ByteArray(300) { it.toByte() }
        val p = BleFrameParser()
        val one = p.feed(frame(byteArrayOf(0, 0x21, 9, 9) + big)).single()
        assertEquals(300, one.assembled!!.size)
        val a = p.feed(frame(byteArrayOf(2, 0x41, 7, 7, 1, 2))).single(); assertNull(a.assembled)
        p.feed(frame(byteArrayOf(4, 0x41, 3)))
        val last = p.feed(frame(byteArrayOf(6, 0x41, 4))).single()
        assertArrayEquals(byteArrayOf(1, 2, 3, 4), last.assembled); assertEquals(7, last.assembledService)
    }
}
