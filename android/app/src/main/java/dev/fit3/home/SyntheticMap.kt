package dev.fit3.home

import java.nio.ByteBuffer
import java.nio.ByteOrder

/** A dense, route-free test map. Its origin is 0,0, so it is not a real GPS map. */
object SyntheticMap {
    fun bytes(): ByteArray {
        val b = ByteBuffer.allocate(512 * 1024).order(ByteOrder.LITTLE_ENDIAN)
        b.put("MAP1".toByteArray(Charsets.US_ASCII)).putShort(514).putShort(0)
            .putInt(0).putInt(0).putInt(0)
        repeat(514) { i ->
            val n = if (i < 512) 255 else 125
            b.put((i % 4).toByte()).put(n.toByte())
            repeat(n) { j -> b.putShort(((j - 127) * 16).toShort()).putShort(((i - 257) * 10).toShort()) }
        }
        check(!b.hasRemaining())
        return b.array()
    }

    /** Requires an existing valid index and guard; only slot zero and its index are replaced. */
    fun send(files: BandFiles): String {
        val guard = files.read(MapSlots.GUARD_PATH, MapSlots.GUARD.size)
        if (guard?.contentEquals(MapSlots.GUARD) != true) throw BandFiles.BandException("Map slot guard missing or invalid; no files changed")
        val index = files.read(MapSlots.PATH, MapSlots.SIZE)
            ?: throw BandFiles.BandException("Map slot index missing; no files changed")
        val original = MapSlots.decode(index)
        val map = bytes()
        val refs = ByteArray(464).also { "REF1".toByteArray(Charsets.US_ASCII).copyInto(it) }
        MapSend.replaceSlot(files, original, 0, map, refs, "Synthetic 512 KiB")
        return "Synthetic 512 KiB map written to slot 0 and read back identical; other slot entries preserved"
    }
}
