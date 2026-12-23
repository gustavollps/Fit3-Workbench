package dev.fit3.home

/**
 * EXPERIMENTAL (BLE reserved-seq probe, see docs/ble-reserved-seq-probe.md). Pure parser for the frame layout
 * described upstream (github.com/yksen/fit3-toolkit docs/ble.md; unverified here). Deliberately tolerant: it
 * resynchronises on a valid CRC and does not reject frames over flag-bit rules, it only reports them.
 *
 * Frame = prefix + body + CRC16(body, 2 bytes, high byte first). Prefix: `Lhi Llo` followed by CRC16 of those two bytes,
 * for every body length (measured 2026-12-21 on the band: a 23-byte body is `00 17 0e 40`). The older `L L` form is still accepted. Body: flags, `stream<<5 | number`, then for kinds 0 and 1 the service
 * number twice, then the message.
 */
class BleFrameParser {
    /** One decoded frame. [message] is this frame's own payload; [assembled] is set when a message is complete (kind 0, or kind 3 after a kind 1). */
    class Frame(
        val flags: Int, val stream: Int, val number: Int, val service: Int?, val serviceRepeatMatches: Boolean,
        val message: ByteArray, val assembled: ByteArray?, val assembledService: Int?,
    ) {
        val kind get() = (flags shr 1) and 3
        val controlBits get() = (flags shr 6) and 3
        override fun toString() = "flags=%02x kind=%d ctlbits=%d stream=%d num=%d svc=%s msg=%s".format(flags, kind, controlBits, stream, number, service?.toString() ?: "-", hex(message))
    }

    /** Service-7 reply-sender message `8a 02 01 <seq u32 LE> 0a <len> <text>`; [seq] is unsigned. */
    class Reply(val seq: Long, val text: String) {
        val reserved get() = seq == 0xFFFFFFFEL || seq == 0xFFFFFFFDL
        override fun toString() = "seq=0x%08X text=\"%s\"".format(seq, text)
    }

    private var buf = ByteArray(0)
    private val partial = HashMap<Int, Pair<Int, java.io.ByteArrayOutputStream>>() // stream -> (service, bytes so far)
    var garbageBytes = 0L; private set

    fun reset() { buf = ByteArray(0); partial.clear() }

    /** Appends one notification and returns the frames completed by it. */
    fun feed(chunk: ByteArray): List<Frame> {
        buf += chunk
        if (buf.size > MAX_BUFFER) { garbageBytes += buf.size - MAX_BUFFER; buf = buf.copyOfRange(buf.size - MAX_BUFFER, buf.size) }
        val out = ArrayList<Frame>()
        var i = 0
        while (i < buf.size) {
            when (val r = tryFrame(buf, i)) {
                is Result.Ok -> { decode(r.body)?.let { out += it }; i = r.next }
                Result.Incomplete -> break
                Result.Bad -> { i++; garbageBytes++ }
            }
        }
        buf = buf.copyOfRange(i, buf.size)
        return out
    }

    private sealed class Result {
        class Ok(val body: ByteArray, val next: Int) : Result()
        object Incomplete : Result()
        object Bad : Result()
    }

    private fun u(b: ByteArray, i: Int) = b[i].toInt() and 0xFF

    private fun tryFrame(b: ByteArray, at: Int): Result {
        var incomplete = false
        if (at + 1 >= b.size) return Result.Incomplete
        // Short prefix `L L`.
        if (b[at] == b[at + 1] && u(b, at) >= MIN_BODY) {
            val len = u(b, at); val end = at + 2 + len + 2
            if (end <= b.size) { if (crcOk(b, at + 2, len)) return Result.Ok(b.copyOfRange(at + 2, at + 2 + len), end) } else incomplete = true
        }
        // Long prefix `Lhi Llo crc16`.
        if (at + 3 < b.size) {
            val len = (u(b, at) shl 8) or u(b, at + 1)
            if (len >= MIN_BODY && crc16(b, at, 2) == ((u(b, at + 2) shl 8) or u(b, at + 3))) {
                val end = at + 4 + len + 2
                if (end <= b.size) { if (crcOk(b, at + 4, len)) return Result.Ok(b.copyOfRange(at + 4, at + 4 + len), end) } else incomplete = true
            }
        } else incomplete = true // too short to tell the long prefix yet
        return if (incomplete) Result.Incomplete else Result.Bad
    }

    private fun crcOk(b: ByteArray, from: Int, len: Int) = crc16(b, from, len) == ((u(b, from + len) shl 8) or u(b, from + len + 1))

    private fun decode(body: ByteArray): Frame? {
        if (body.size < 2) return null
        val flags = u(body, 0); val id = u(body, 1)
        val kind = (flags shr 1) and 3
        val stream = id shr 5; val number = id and 0x1F
        var service: Int? = null; var match = true; var off = 2
        if ((kind == 0 || kind == 1) && body.size >= 4) { service = u(body, 2); match = u(body, 2) == u(body, 3); off = 4 }
        val msg = body.copyOfRange(minOf(off, body.size), body.size)
        var assembled: ByteArray? = null; var asmSvc: Int? = null
        when (kind) {
            0 -> { assembled = msg; asmSvc = service }
            1 -> partial[stream] = (service ?: -1) to java.io.ByteArrayOutputStream().also { it.write(msg) }
            2 -> partial[stream]?.second?.write(msg)
            3 -> partial.remove(stream)?.let { (svc, bytes) -> bytes.write(msg); assembled = bytes.toByteArray(); asmSvc = svc.takeIf { it >= 0 } }
        }
        return Frame(flags, stream, number, service, match, msg, assembled, asmSvc)
    }

    companion object {
        const val MAX_BUFFER = 4096
        private const val MIN_BODY = 2

        /** CRC-16/ARC: reflected polynomial 0xA001, init 0. Check value for "123456789" is 0xBB3D. */
        fun crc16(b: ByteArray, from: Int = 0, len: Int = b.size - from): Int {
            var crc = 0
            for (k in from until from + len) {
                crc = crc xor (b[k].toInt() and 0xFF)
                repeat(8) { crc = if (crc and 1 != 0) (crc ushr 1) xor 0xA001 else crc ushr 1 }
            }
            return crc and 0xFFFF
        }

        fun hex(b: ByteArray) = b.joinToString(" ") { "%02x".format(it.toInt() and 0xFF) }

        /** Decodes an assembled service-7 message of the form `8a 02 01 <seq LE> 0a <len> <text>`; null if it does not match. */
        fun decodeReply(message: ByteArray): Reply? {
            if (message.size < 9 || message[0] != 0x8A.toByte() || message[1] != 2.toByte() || message[2] != 1.toByte()) return null
            var seq = 0L
            for (k in 0 until 4) seq = seq or ((message[3 + k].toLong() and 0xFF) shl (8 * k))
            if (message[7] != 0x0A.toByte()) return null
            val len = message[8].toInt() and 0xFF
            val end = minOf(message.size, 9 + len)
            return Reply(seq, String(message, 9, end - 9, Charsets.UTF_8))
        }
    }
}
