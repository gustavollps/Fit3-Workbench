package dev.fit3.home

import java.util.zip.CRC32

/**
 * The reply keyboard selection, /user/kbd.cfg: which installed Hub slot the "Write reply" row of the patched firmware opens (docs/reply-keyboard.md).
 * Format owner: watch/kbd_config.h (`kbd_cfg_parse`): "KBD1", slot 0..15, three zero bytes, the slot's .f3x header `crc` when it was selected (LE),
 * CRC-32 of those 12 bytes (LE); 16 bytes exactly. "None" is [NONE_MARKER] (16 zero bytes: wrong magic, so the glue shows "No keyboard selected"),
 * because the file service cannot delete. Written only from a user action in the Reply keyboard section of Settings.
 */
object ReplyKeyboard {
    const val PATH = "/user/kbd.cfg"
    const val SIZE = 16
    private val MAGIC = "KBD1".toByteArray(Charsets.US_ASCII)
    /** A fixed-size file that kbd_cfg_parse rejects (magic check): the glue then shows "No keyboard selected". */
    val NONE_MARKER = ByteArray(SIZE)
    /** The .f3x header: "F3X1" at 0, the CRC-32 of everything after the header at 24, the name at 28..51 (watch/f3x_builder.py, [F3x.parse]). */
    const val HEADER = 64

    private fun u32(b: ByteArray, at: Int) = (0..3).fold(0L) { a, i -> a or ((b[at + i].toLong() and 0xFF) shl (8 * i)) }
    private fun le32(v: Long) = ByteArray(4) { (v shr (8 * it)).toByte() }

    /** The 16 bytes that select [slot] (0..15) whose .f3x header `crc` field is [headerCrc] (an unsigned 32-bit value). */
    fun encode(slot: Int, headerCrc: Long): ByteArray {
        require(slot in 0 until BandInstall.SLOTS) { "slot must be 0..${BandInstall.SLOTS - 1}" }
        require(headerCrc in 0..0xFFFFFFFFL) { "header crc must be an unsigned 32-bit value" }
        val body = MAGIC + byteArrayOf(slot.toByte(), 0, 0, 0) + le32(headerCrc)
        return body + le32(CRC32().apply { update(body) }.value)
    }

    /** A valid selection as kbd_cfg_parse reads it. */
    data class Selection(val slot: Int, val headerCrc: Long)

    /** The selection in [data] (the file as read), or null when the glue would show "No keyboard selected" (missing, the None marker, any invalid file). */
    fun decode(data: ByteArray?): Selection? {
        if (data == null || data.size != SIZE || !data.copyOfRange(0, 4).contentEquals(MAGIC)) return null
        val slot = data[4].toInt() and 0xFF
        if (slot >= BandInstall.SLOTS || data[5].toInt() != 0 || data[6].toInt() != 0 || data[7].toInt() != 0) return null
        if (u32(data, 12) != CRC32().apply { update(data, 0, 12) }.value) return null
        return Selection(slot, u32(data, 8))
    }

    /** The header of an .f3x slot file: its `crc` field and name; null when [head] is not an .f3x header (a tombstone, too short). */
    data class Header(val crc: Long, val name: String)
    fun header(head: ByteArray?): Header? {
        if (head == null || head.size < HEADER || !head.copyOfRange(0, 4).contentEquals("F3X1".toByteArray(Charsets.US_ASCII))) return null
        val name = head.copyOfRange(28, 52)
        if (name[23].toInt() != 0 || name[0].toInt() == 0) return null
        return Header(u32(head, 24), String(name, Charsets.US_ASCII).trimEnd('\u0000'))
    }

    /**
     * An installed app the user can pick: Hub [slot] holds the app [name]. [version] is the catalog version of its exact bytes (null: not a known build);
     * [preferred]: its name contains "keyboard" or the catalog flags it keyboard, so it is listed first.
     */
    data class Choice(val slot: Int, val name: String, val version: String? = null, val preferred: Boolean = false)

    /**
     * Every installed app of [table] (the band cannot say which apps are keyboards): the preferred ones first, then the rest, each group by slot.
     * The version comes from the catalog entry with the slot's bytes, else the catalog history of that name, else the version stamped in its header.
     */
    fun choices(index: BandApps.Index, table: List<BandInstall.Slot?>?): List<Choice> {
        val flagged = index.entries.filter { it.keyboard && it.discoveredSlot == null }.map { it.name }.toSet()
        return table.orEmpty().mapIndexedNotNull { slot, s ->
            val name = s?.name ?: return@mapIndexedNotNull null
            val version = index.entries.firstOrNull { it.discoveredSlot == null && it.sha256 == s.sha256 && it.version.isNotEmpty() }?.version
                ?: index.versionOf(name, s)
            Choice(slot, name, version, name in flagged || name.contains("keyboard", ignoreCase = true))
        }.sortedBy { if (it.preferred) 0 else 1 }
    }

    /** What the band holds: [NONE] (no valid selection), [OK] (the slot's header still matches), [CHANGED] (the slot was overwritten or emptied: "Keyboard changed" on the band). */
    enum class State { NONE, OK, CHANGED }
    data class Current(val state: State, val slot: Int? = null, val name: String? = null)

    /** Pure: the state of [selection] given the selected slot's current header ([slotHeader], null = empty, tombstone or unreadable). */
    fun current(selection: Selection?, slotHeader: Header?): Current = when {
        selection == null -> Current(State.NONE)
        slotHeader == null || slotHeader.crc != selection.headerCrc -> Current(State.CHANGED, selection.slot, slotHeader?.name)
        else -> Current(State.OK, selection.slot, slotHeader.name)
    }

    /** Reads the slot header ([BandFiles.readPrefix]: one block, not the whole app). */
    fun readHeader(files: BandFiles, slot: Int): Header? = header(files.readPrefix(BandInstall.slotPath(slot), HEADER)?.first)

    /** Reads kbd.cfg and, when it holds a selection, that slot's header. */
    fun read(files: BandFiles): Current {
        val sel = decode(files.readRetry(PATH, 1024))
        return current(sel, sel?.let { readHeader(files, it.slot) })
    }

    /**
     * Selects [choice] (null = None): reads the slot's header now and requires the app named in the choice there (the cached table may be stale),
     * then writes kbd.cfg and reads it back. Returns what the band now holds.
     */
    fun select(files: BandFiles, choice: Choice?): Current {
        if (choice == null) { BandInstall.writeKbdCfg(files, NONE_MARKER); return Current(State.NONE) }
        val head = readHeader(files, choice.slot)
            ?: throw BandInstall.InstallException("slot ${choice.slot} holds no app now: read the band again; nothing was written")
        if (head.name != choice.name) throw BandInstall.InstallException("slot ${choice.slot} holds \"${head.name}\", not \"${choice.name}\": read the band again; nothing was written")
        BandInstall.writeKbdCfg(files, encode(choice.slot, head.crc))
        return Current(State.OK, choice.slot, head.name)
    }
}
