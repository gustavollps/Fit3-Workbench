package dev.fit3.home

import java.util.zip.CRC32

/** Stable command IDs are independent of positions and icons, so moving a button preserves its scene. */
object HomeLayoutModel {
    const val PATH = "/user/home_layout.bin"
    const val COUNT = 24
    const val EMPTY = 255
    val iconNames = listOf("Kitchen", "Living room", "Climbing wall", "Porch", "Pool", "Office", "Bedroom", "All off", "Bathroom", "Attic", "Yard", "Garage", "Corridor", "Closet", "Generic")
    val iconGlyphs = listOf("🍳", "🛋", "🧗", "🏠", "🏊", "💼", "🛏", "⏻", "🚿", "🏚", "🌳", "🚗", "🚪", "👕", "⏻")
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
            require(c.command != 8 || c.icon == 7) { "All off must use its own icon" }
            require(ids.add(c.command)) { "Duplicate command" }
        }
    }
    fun encode(cells: List<Cell>): ByteArray {
        validate(cells)
        val body = "HCL1".toByteArray(Charsets.US_ASCII) + cells.flatMap { listOf(it.command.toByte(), it.icon.toByte()) }.toByteArray()
        val crc = CRC32().apply { update(body) }.value
        return body + ByteArray(4) { (crc shr (8 * it)).toByte() }
    }
    const val BAND_SIZE_V2 = 152
    const val BAND_SIZE = 1904
    const val GENERIC = 14
    data class Generic(val off: Int, val name: String, val onLabel: String = "On", val offLabel: String = "Off")
    private fun validLabel(s: String) = s.length in 1..23 && s.all { it.code in 32..126 }
    fun validateGeneric(value: Generic) {
        require(value.off in 1..COUNT && value.off != 8 && listOf(value.name, value.onLabel, value.offLabel).all(::validLabel)) { "Names must contain 1–23 printable ASCII characters" }
    }
    /** HCL2 extends the existing layout with a stable scene number for each cell. */
    fun encodeBand(cells: List<Cell>, numbers: Map<Int, Int>, generic: Map<Int, Generic> = emptyMap(), names: Map<Int, String> = emptyMap()): ByteArray {
        validate(cells)
        val badges = cells.flatMap { cell ->
            val n = if (cell == empty || cell.command == 8) 0 else (numbers[cell.command] ?: 1).let { if (it > 1) it else 0 }
            require(n >= 0) { "Invalid scene number" }
            List(4) { (n ushr (8 * it)).toByte() }
        }.toByteArray()
        val ids = cells.filter { it != empty }.map { it.command }.toMutableSet()
        val extras = cells.flatMap { cell ->
            if (cell.icon != GENERIC) {
                val name = names[cell.command].orEmpty()
                require(name.isEmpty() || validLabel(name)) { "Invalid button name" }
                listOf(0.toByte()) + name.toByteArray(Charsets.US_ASCII).toList() + List(24 - name.length + 48) { 0.toByte() }
            } else {
                val g = requireNotNull(generic[cell.command]) { "Generic device is missing its actions" }
                validateGeneric(g)
                require(ids.add(g.off)) { "Duplicate command" }
                fun label(s: String) = s.toByteArray(Charsets.US_ASCII).toList() + List(24 - s.length) { 0.toByte() }
                listOf(g.off.toByte()) + label(g.name) + label(g.onLabel) + label(g.offLabel)
            }
        }.toByteArray()
        val body = "HCL3".toByteArray(Charsets.US_ASCII) + cells.flatMap { listOf(it.command.toByte(), it.icon.toByte()) }.toByteArray() + badges + extras
        val crc = CRC32().apply { update(body) }.value
        return body + ByteArray(4) { (crc shr (8 * it)).toByte() }
    }
    fun decode(data: ByteArray): List<Cell> {
        val legacy = data.size == 56 && data.copyOfRange(0, 4).contentEquals("HCL1".toByteArray(Charsets.US_ASCII))
        val current = data.size == BAND_SIZE_V2 && data.copyOfRange(0, 4).contentEquals("HCL2".toByteArray(Charsets.US_ASCII))
        val v3 = data.size == BAND_SIZE && data.copyOfRange(0, 4).contentEquals("HCL3".toByteArray(Charsets.US_ASCII))
        require(legacy || current || v3) { "Invalid layout file" }
        val crcOffset = data.size - 4
        val crc = CRC32().apply { update(data, 0, crcOffset) }.value
        val stored = (0..3).fold(0L) { a, i -> a or ((data[crcOffset + i].toLong() and 255) shl (8 * i)) }
        require(crc == stored) { "Layout checksum does not match" }
        return List(COUNT) { Cell(data[4 + 2 * it].toInt() and 255, data[5 + 2 * it].toInt() and 255) }.also { cells ->
            validate(cells)
            if (v3) decodeGeneric(data, cells)
        }
    }
    fun decodeGeneric(data: ByteArray, cells: List<Cell>): Map<Int, Generic> {
        if (data.size != BAND_SIZE) return emptyMap()
        val ids = cells.filter { it != empty }.map { it.command }.toMutableSet()
        return buildMap {
            cells.forEachIndexed { i, cell ->
                val offset = 148 + i * 73
                if (cell.icon == GENERIC) {
                    fun label(start: Int): String {
                        val bytes = data.copyOfRange(start, start + 24)
                        val end = bytes.indexOf(0)
                        require(end > 0 && bytes.take(end).all { (it.toInt() and 255) in 32..126 } && bytes.drop(end).all { it == 0.toByte() }) { "Invalid generic name" }
                        return bytes.copyOfRange(0, end).toString(Charsets.US_ASCII)
                    }
                    val g = Generic(data[offset].toInt() and 255, label(offset + 1), label(offset + 25), label(offset + 49))
                    validateGeneric(g); require(ids.add(g.off)) { "Duplicate command" }; put(cell.command, g)
                } else {
                    require(data[offset] == 0.toByte() && (25 until 73).all { data[offset + it] == 0.toByte() }) { "Unexpected generic fields" }
                    val bytes = data.copyOfRange(offset + 1, offset + 25); val end = bytes.indexOf(0)
                    require(end >= 0 && bytes.take(end).all { (it.toInt() and 255) in 32..126 } && bytes.drop(end).all { it == 0.toByte() }) { "Invalid button name" }
                }
            }
        }
    }
    fun decodeNames(data: ByteArray, cells: List<Cell>): Map<Int, String> {
        if (data.size != BAND_SIZE) return emptyMap()
        return cells.mapIndexedNotNull { i, cell ->
            if (cell == empty || cell.icon == GENERIC) null else {
                val bytes = data.copyOfRange(149 + i * 73, 173 + i * 73)
                val end = bytes.indexOf(0)
                if (end <= 0) null else cell.command to bytes.copyOfRange(0, end).toString(Charsets.US_ASCII)
            }
        }.toMap()
    }
    fun saveString(cells: List<Cell>) = encode(cells).joinToString("") { "%02x".format(it.toInt() and 255) }
    fun loadString(value: String?): List<Cell>? = runCatching {
        require(value != null && value.length == 112)
        decode(ByteArray(56) { value.substring(it * 2, it * 2 + 2).toInt(16).toByte() })
    }.getOrNull()
    fun nextCommand(cells: List<Cell>, icon: Int): Int? {
        val used = cells.map { it.command }.toSet()
        if (icon == 7 && 8 !in used) return 8
        return (1..COUNT).firstOrNull { it != 8 && it !in used }
    }
}
