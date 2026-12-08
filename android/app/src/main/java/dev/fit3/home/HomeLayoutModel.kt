package dev.fit3.home

import java.util.zip.CRC32

/** Stable command IDs are independent of positions and icons, so moving a button preserves its scene. */
object HomeLayoutModel {
    const val PATH = "/user/home_layout.bin"
    const val COUNT = 24
    const val EMPTY = 255
    val iconNames = listOf("Kitchen", "Living room", "Climbing wall", "Porch", "Pool", "Office", "Bedroom", "All off", "Bathroom", "Attic", "Yard", "Garage", "Corridor", "Closet")
    val iconGlyphs = listOf("🍳", "🛋", "🧗", "🏠", "🏊", "💼", "🛏", "⏻", "🚿", "🏚", "🌳", "🚗", "🚪", "👕")
    data class Cell(val command: Int, val icon: Int)
    val empty = Cell(EMPTY, EMPTY)
    val default = List(COUNT) { if (it < 8) Cell(it + 1, it) else empty }
    fun commandName(id: Int) = when (id) {
        in 1..7 -> iconNames[id - 1]
        8 -> "All off"
        in 9..24 -> "Button $id"
        else -> "Unknown"
    }
    fun validate(cells: List<Cell>) {
        require(cells.size == COUNT) { "Expected 24 cells" }
        val ids = HashSet<Int>()
        cells.forEach { c ->
            if (c == empty) return@forEach
            require(c.command in 1..COUNT && c.icon in iconNames.indices) { "Invalid button" }
            require((c.command == 8) == (c.icon == 7)) { "All off must use its own icon" }
            require(ids.add(c.command)) { "Duplicate command" }
        }
    }
    /** Local preferences store command/icon pairs without band-only scene badges. */
    fun encode(cells: List<Cell>): ByteArray {
        validate(cells)
        val body = "HCL1".toByteArray(Charsets.US_ASCII) + cells.flatMap { listOf(it.command.toByte(), it.icon.toByte()) }.toByteArray()
        val crc = CRC32().apply { update(body) }.value
        return body + ByteArray(4) { (crc shr (8 * it)).toByte() }
    }
    const val BAND_SIZE = 152
    /** HCL2 stores a stable scene number for each band cell. */
    fun encodeBand(cells: List<Cell>, numbers: Map<Int, Int>): ByteArray {
        validate(cells)
        val badges = cells.flatMap { cell ->
            val n = if (cell == empty || cell.command == 8) 0 else (numbers[cell.command] ?: 1).let { if (it > 1) it else 0 }
            require(n >= 0) { "Invalid scene number" }
            List(4) { (n ushr (8 * it)).toByte() }
        }.toByteArray()
        val body = "HCL2".toByteArray(Charsets.US_ASCII) + cells.flatMap { listOf(it.command.toByte(), it.icon.toByte()) }.toByteArray() + badges
        val crc = CRC32().apply { update(body) }.value
        return body + ByteArray(4) { (crc shr (8 * it)).toByte() }
    }
    /** Decode the current band layout; local preference records are a separate format. */
    fun decode(data: ByteArray): List<Cell> {
        require(data.size == BAND_SIZE && data.copyOfRange(0, 4).contentEquals("HCL2".toByteArray(Charsets.US_ASCII))) { "Invalid band layout file" }
        return decodeCells(data)
    }
    private fun decodeLocal(data: ByteArray): List<Cell> {
        require(data.size == 56 && data.copyOfRange(0, 4).contentEquals("HCL1".toByteArray(Charsets.US_ASCII))) { "Invalid local layout" }
        return decodeCells(data)
    }
    private fun decodeCells(data: ByteArray): List<Cell> {
        val crcOffset = data.size - 4
        val crc = CRC32().apply { update(data, 0, crcOffset) }.value
        val stored = (0..3).fold(0L) { a, i -> a or ((data[crcOffset + i].toLong() and 255) shl (8 * i)) }
        require(crc == stored) { "Layout checksum does not match" }
        return List(COUNT) { Cell(data[4 + 2 * it].toInt() and 255, data[5 + 2 * it].toInt() and 255) }.also(::validate)
    }
    fun saveString(cells: List<Cell>) = encode(cells).joinToString("") { "%02x".format(it.toInt() and 255) }
    fun loadString(value: String?): List<Cell>? = runCatching {
        require(value != null && value.length == 112)
        decodeLocal(ByteArray(56) { value.substring(it * 2, it * 2 + 2).toInt(16).toByte() })
    }.getOrNull()
    fun nextCommand(cells: List<Cell>, icon: Int): Int? {
        val used = cells.map { it.command }.toSet()
        if (icon == 7) return 8.takeIf { it !in used }
        return (1..COUNT).firstOrNull { it != 8 && it !in used }
    }
}
