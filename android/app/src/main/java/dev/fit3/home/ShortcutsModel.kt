package dev.fit3.home

/** Pure logic of the Shortcuts card: the 8 cells (2 columns x 4 rows, row-major) of the Shortcuts band app, each a hub slot or empty. */
object ShortcutsModel {
    const val NONE = BandInstall.SHORTCUT_NONE
    const val COLUMNS = 2
    /** The band app is listed under this name in the slot table; it is never offered as a shortcut to itself. */
    const val APP_NAME = "Shortcuts"
    enum class Dir { UP, DOWN, LEFT, RIGHT }

    val EMPTY: List<Int> = List(BandInstall.SHORTCUT_COUNT) { NONE }

    /** Slots a cell can take: installed apps (names from the last band read, null = not an app) that no other cell uses, not the Shortcuts app. */
    fun options(names: List<String?>, cells: List<Int>, cell: Int): List<Int> =
        names.withIndex().filter { it.value != null && it.value != APP_NAME && cells.withIndex().none { c -> c.index != cell && c.value == it.index } }.map { it.index }

    /** Before any read every slot not used elsewhere is offered; the cell's current slot is always listed so it is never silently dropped. */
    fun optionsFor(names: List<String?>, cells: List<Int>, cell: Int): List<Int> {
        val base = if (names.all { it == null }) (0 until BandInstall.SLOTS).filter { s -> cells.withIndex().none { it.index != cell && it.value == s } } else options(names, cells, cell)
        val cur = cells[cell]
        return if (cur != NONE && cur !in base) (base + cur).sorted() else base
    }

    /** Puts [slot] (or NONE) in [cell]; a slot another cell already holds is refused (list unchanged). */
    fun set(cells: List<Int>, cell: Int, slot: Int): List<Int> {
        if (cell !in cells.indices || (slot != NONE && slot !in 0 until BandInstall.SLOTS)) return cells
        if (slot != NONE && cells.withIndex().any { it.index != cell && it.value == slot }) return cells
        return cells.toMutableList().also { it[cell] = slot }
    }

    fun clear(cells: List<Int>, cell: Int) = set(cells, cell, NONE)

    fun swap(cells: List<Int>, a: Int, b: Int): List<Int> {
        if (a !in cells.indices || b !in cells.indices) return cells
        return cells.toMutableList().also { it[a] = cells[b]; it[b] = cells[a] }
    }

    /** Takes the entry at [from] out and inserts it at [to]; the cells in between shift by one. */
    fun move(cells: List<Int>, from: Int, to: Int): List<Int> {
        if (from !in cells.indices || to !in cells.indices) return cells
        return cells.toMutableList().also { val v = it.removeAt(from); it.add(to, v) }
    }

    /** The cell next to [cell] in direction [d], or null at the edge of the grid. */
    fun neighbour(cell: Int, d: Dir): Int? {
        val n = BandInstall.SHORTCUT_COUNT
        val r = when (d) {
            Dir.UP -> cell - COLUMNS
            Dir.DOWN -> cell + COLUMNS
            Dir.LEFT -> if (cell % COLUMNS == 0) -1 else cell - 1
            Dir.RIGHT -> if (cell % COLUMNS == COLUMNS - 1) -1 else cell + 1
        }
        return if (r in 0 until n) r else null
    }

    /** The cells of a shortcuts.cfg read from the band; a missing or invalid file reads as all empty (second = true). */
    fun fromBand(file: ByteArray?): Pair<List<Int>, Boolean> {
        if (file == null) return EMPTY to true
        return runCatching { BandInstall.decodeShortcutsCfg(file) to false }.getOrDefault(EMPTY to true)
    }

    fun encodeSaved(cells: List<Int>) = cells.joinToString(",")
    fun decodeSaved(text: String?): List<Int>? {
        val v = text?.split(',')?.map { it.trim().toIntOrNull() ?: return null } ?: return null
        if (v.size != BandInstall.SHORTCUT_COUNT || !v.all { it in 0 until BandInstall.SLOTS || it == NONE }) return null
        return if (v.filter { it != NONE }.let { it.size == it.toSet().size }) v else null
    }
}
