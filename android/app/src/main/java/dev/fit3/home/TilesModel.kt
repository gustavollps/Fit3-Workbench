package dev.fit3.home

/** Pure logic of the Tiles card: which app each of the five blanked stock tiles hosts. */
object TilesModel {
    /** Slots chosen by more than one tile (tiles_cfg.py allows it, but an app that saves files would then have two instances). */
    fun duplicates(selection: List<Int>): Set<Int> =
        selection.filter { it in 0 until BandInstall.SLOTS }.groupingBy { it }.eachCount().filterValues { it > 1 }.keys

    /** The choices a selector offers: none, then every slot holding an app (names from the last read of the band; null = not an app). */
    fun options(names: List<String?>): List<Int> = listOf(BandInstall.TILE_NONE) + names.withIndex().filter { it.value != null }.map { it.index }

    /** The saved slot is shown even when the band no longer lists an app there, so the selection is never silently dropped. */
    fun optionsFor(names: List<String?>, current: Int, position: Int = 0): List<Int> {
        val slots = options(names).filter { it != BandInstall.TILE_NONE }.toMutableList()
        if (current in 0 until BandInstall.SLOTS && current !in slots) slots.add(current)
        return listOf(BandInstall.TILE_NONE) + (if (position > 0) listOf(BandInstall.TILE_ORIGINAL) else emptyList()) + slots.sorted()
    }

    /** Read a valid tiles.cfg, or use defaults only if the file is absent; reject invalid data. */
    fun fromBand(file: ByteArray?): Pair<List<Int>, Boolean> {
        if (file == null) return BandInstall.TILE_DEFAULTS to true
        return BandInstall.decodeTilesCfg(file) to false
    }

    fun encodeSaved(selection: List<Int>) = selection.joinToString(",")
    fun decodeSaved(text: String?): List<Int>? {
        val v = text?.split(',')?.map { it.trim().toIntOrNull() ?: return null } ?: return null
        return if (BandInstall.validTileChoices(v)) v else null
    }
}
