package dev.fit3.home.map

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * The live position record the band's map app reads from [PATH]: exactly 24 bytes, little endian.
 * "POS2", u32 sequence, i32 x (sixteenths of a metre east of the map origin), i32 y (sixteenths of a metre north), u16 percent (0xFFFF unknown), u16 accuracy radius metres (0 unknown), u32 remaining m (0xFFFFFFFF unknown).
 */
data class MapPos(val seq: Int, val x: Int, val y: Int, val percent: Int?, val remainingM: Long?, val accuracyM: Int? = null, val mapCrc: Long? = null) {
    fun encode(): ByteArray {
        require(percent == null || percent in 0..100) { "percent" }
        require(remainingM == null || remainingM in 0..0xFFFFFFFEL) { "remaining" }
        require(accuracyM == null || accuracyM in 1..65535) { "accuracy" }
        require(mapCrc == null || mapCrc in 0..0xffffffffL) { "map CRC" }
        val b = ByteBuffer.allocate(if (mapCrc == null) SIZE else SIZE + 4).order(ByteOrder.LITTLE_ENDIAN)
        b.put(if (mapCrc == null) MAGIC else MAGIC3).putInt(seq).putInt(x).putInt(y).putShort((percent ?: 0xFFFF).toShort()).putShort((accuracyM ?: 0).toShort()).putInt((remainingM ?: 0xFFFFFFFFL).toInt())
        if (mapCrc != null) b.putInt(mapCrc.toInt())
        return b.array()
    }

    companion object {
        const val PATH = "${dev.fit3.home.MapSlots.DIR}/mappos.bin"
        const val SIZE = 24
        private val MAGIC = "POS2".toByteArray(Charsets.ISO_8859_1)
        private val MAGIC3 = "POS3".toByteArray(Charsets.ISO_8859_1)

        fun decode(data: ByteArray): MapPos? {
            if (!(data.size == SIZE && data.copyOf(4).contentEquals(MAGIC)) && !(data.size == SIZE + 4 && data.copyOf(4).contentEquals(MAGIC3))) return null
            val b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN); b.position(4)
            val seq = b.getInt(); val x = b.getInt(); val y = b.getInt()
            val pct = b.getShort().toInt() and 0xFFFF; val accuracy = b.getShort().toInt() and 0xFFFF; val rem = b.getInt().toLong() and 0xFFFFFFFFL
            return MapPos(seq, x, y, if (pct == 0xFFFF) null else pct, if (rem == 0xFFFFFFFFL) null else rem, accuracy.takeIf { it != 0 }, if (data.size == SIZE + 4) b.int.toLong() and 0xffffffffL else null)
        }
    }
}
