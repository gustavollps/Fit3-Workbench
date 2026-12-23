package dev.fit3.home

import dev.fit3.home.map.MapFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

/** Fixed band map slots. A blank name means the slot is unavailable. */
object MapSlots {
    /** The Map app's data folder (watch/mapdir.h `MAP_DIR`), created by the band app when it first runs; a write before that fails with [BandFiles.AppDataFolderMissing]. */
    const val DIR = "${BandFiles.APPDATA_DIR}/map"
    const val PATH = "$DIR/mapslots.bin"
    const val ACTIVE_PATH = "$DIR/mapactive.bin"
    const val GUARD_PATH = "$DIR/mapmulti.bin"
    val GUARD = "MMU1".toByteArray(Charsets.US_ASCII)
    const val SIZE = 148
    const val NAME_BYTES = 24
    val maps = listOf("$DIR/map.bin", "$DIR/map2.bin", "$DIR/map3.bin", "$DIR/map4.bin")
    val refs = listOf("$DIR/maprefs.bin", "$DIR/maprefs2.bin", "$DIR/maprefs3.bin", "$DIR/maprefs4.bin")
    data class Entry(val crc: Long, val size: Int, val refsCrc: Long, val name: String)
    data class Active(val slot: Int, val crc: Long)
    fun crc(bytes: ByteArray): Long = CRC32().apply { update(bytes) }.value
    fun encode(slots: List<Entry?>): ByteArray {
        require(slots.size == 4)
        val b = ByteBuffer.allocate(SIZE).order(ByteOrder.LITTLE_ENDIAN)
        b.put("MSL1".toByteArray(Charsets.US_ASCII))
        slots.forEach { e ->
            if (e == null) { repeat(36) { b.put(0) } } else {
                require(e.size in 1..MapFile.BUDGET_BYTES && e.name.isNotBlank() && e.name.length <= NAME_BYTES && e.name.all { it in ' '..'~' })
                val name = e.name.toByteArray(Charsets.US_ASCII)
                b.putInt(e.crc.toInt()).putInt(e.size).putInt(e.refsCrc.toInt()).put(name)
                repeat(NAME_BYTES - name.size) { b.put(0) }
            }
        }
        return b.array()
    }
    fun decode(bytes: ByteArray): List<Entry?> {
        require(bytes.size == SIZE && bytes.copyOfRange(0, 4).contentEquals("MSL1".toByteArray(Charsets.US_ASCII))) { "Invalid band map index" }
        val b = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN); b.position(4)
        return List(4) {
            val crc = b.int.toLong() and 0xffffffffL; val size = b.int; val refsCrc = b.int.toLong() and 0xffffffffL
            val nameBytes = ByteArray(NAME_BYTES); b.get(nameBytes)
            val end = nameBytes.indexOf(0).let { if (it < 0) NAME_BYTES else it }
            if (end == 0) { require(crc == 0L && size == 0 && refsCrc == 0L && nameBytes.all { it == 0.toByte() }) { "Invalid empty map slot" }; null }
            else {
                require(size in 1..MapFile.BUDGET_BYTES && nameBytes.take(end).all { (it.toInt() and 255) in 32..126 } && nameBytes.drop(end).all { it == 0.toByte() }) { "Invalid band map entry" }
                Entry(crc, size, refsCrc, String(nameBytes, 0, end, Charsets.US_ASCII))
            }
        }
    }
    fun active(bytes: ByteArray?): Active? {
        if (bytes == null || bytes.size != 12 || !bytes.copyOfRange(0,4).contentEquals("MAS1".toByteArray(Charsets.US_ASCII))) return null
        val b = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN); b.position(4)
        val slot = b.int; val crc = b.int.toLong() and 0xffffffffL
        return if (slot in 0..3) Active(slot, crc) else null
    }
    /** Recovery must never publish a manifest against different or unexpected payloads. */
    fun matchesPending(entries: List<Entry?>, mapData: List<ByteArray?>, pinData: List<ByteArray?>): Boolean {
        if (entries.size != 4 || mapData.size != 4 || pinData.size != 4) return false
        return entries.indices.all { i ->
            val e = entries[i]; val m = mapData[i]; val p = pinData[i]
            if (e == null) m == null && p == null
            else m != null && p != null && m.size == e.size && p.size == 464 && crc(m) == e.crc && crc(p) == e.refsCrc
        }
    }
}
