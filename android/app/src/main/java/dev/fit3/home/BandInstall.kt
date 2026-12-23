package dev.fit3.home

import java.security.MessageDigest
import java.util.zip.CRC32

/**
 * Hub apps and the tile config on the band, through the file service the to-do sync already uses (so Galaxy Wearable can stay connected).
 * The same rules as the toolkit's f3x_install.py and watch/tiles_cfg.py: only /user/hub/a00.f3x .. a15.f3x (a valid .f3x or the tombstone)
 * and /user/tiles.cfg (a valid 13-byte config) can be written, and every write is read back and compared in the same session.
 */
object BandInstall {
    const val SLOTS = 16
    val TOMBSTONE = "F3X-GONE".toByteArray(Charsets.US_ASCII)
    const val TILES_CFG = "/user/tiles.cfg"
    const val TILE_COUNT = 5
    const val TILE_NONE = 0xFF
    const val TILE_ORIGINAL = 0xFE
    const val SHORTCUTS_CFG = "/user/shortcuts.cfg"
    /** The hub's list order: "ORD1" + 28 key bytes (0x20 + slot of an installed app, 0xff after the last); the hub appends apps it does not list (hub.c order_apply). */
    const val HUB_ORDER = "/user/hub.ord"
    const val HUB_KEY_INST = 0x20
    const val HUB_ORDER_MAX = 28
    /** The Shortcuts band app's grid: 2 columns x 4 rows, cells left to right then top to bottom. */
    const val SHORTCUT_COUNT = 8
    const val SHORTCUT_NONE = 0xFF
    /** What the tile glue uses without a valid file (watch/tile_config.h): world clock slot 0, together slot 6, the others none. */
    val TILE_DEFAULTS = listOf(0, 6, TILE_NONE, TILE_NONE, TILE_NONE)
    /** The most a slot file or config read returns; also the largest slot size the cached table may hold ([BandAppsCache]). */
    const val READ_LIMIT = 160 * 1024

    open class InstallException(message: String) : BandFiles.BandException(message)
    /** A write that started and then failed (transfer, read-back or compare): the file on the band is in an unknown state, so what the phone remembers about it is in doubt ([DesyncStore]). */
    class WriteFailed(message: String) : InstallException(message)
    /** Every slot holds an app and none has the new app's name; [table] is what the band holds now, so a caller can offer which app to replace. */
    class NoFreeSlotException(val table: List<Slot?>) : InstallException("all $SLOTS slots are taken: remove one first")

    fun slotPath(n: Int): String { if (n !in 0 until SLOTS) throw InstallException("the slot must be 0..${SLOTS - 1}"); return "/user/hub/a%02d.f3x".format(n) }

    /** null = no file; name null = a tombstone or a file the hub ignores. [version] is the one stamped in the header ([F3x.version]), null when unstamped. */
    data class Slot(val name: String?, val size: Int, val sha256: String? = null, val version: String? = null)

    fun readSlot(files: BandFiles, n: Int): Slot? {
        val data = files.read(slotPath(n), READ_LIMIT) ?: return null
        val app = runCatching { F3x.parse(data) }.getOrNull()
        return Slot(app?.name, data.size, sha256(data), app?.version)
    }

    fun list(files: BandFiles, pause: (Long) -> Unit = { Thread.sleep(it) }, onSlot: (done: Int) -> Unit = {}): List<Slot?> {
        fun scan(report: Boolean) = (0 until SLOTS).map { n ->
            // A missing file's reply is followed by a quiet wait of at least 300 ms inside [BandFiles.read] (drainQuiet), which is longer than this pause, so none is added.
            readSlot(files, n).also { if (it != null) pause(250); if (report) onSlot(n + 1) }
        }
        // A null is the band's generic open error, so a failed link reads as 16 empty slots. A table with no file at all is scanned once more after a pause.
        return scan(true).takeIf { t -> t.any { it != null } } ?: run { pause(BandFiles.RETRY_PAUSE_MS); scan(false) }
    }

    fun describe(table: List<Slot?>): String = table.withIndex().joinToString("\n") { (n, s) ->
        "slot %2d  %s".format(n, when { s == null -> "-"; s.name == null -> "free (not an app)"; else -> "${s.name} (${s.size} bytes)" })
    }

    /** The slot for an app called [name]: the one holding an app of that name (an update), else the first free one; null when none is free. */
    fun chooseSlot(table: List<Slot?>, name: String): Int? {
        val same = table.indexOfFirst { it?.name == name }
        if (same >= 0) return same
        return table.indexOfFirst { it == null || it.name == null }.takeIf { it >= 0 }
    }

    /** [table]: the 16 slots as the band holds them after this install (null for an explicit slot with no hint); [scanned]: it came from a fresh read of every slot in this session, not from a cached hint (then only the installed slot is fresh). */
    data class Installed(val slot: Int, val name: String, val size: Int, val replaced: String?, val table: List<Slot?>? = null, val scanned: Boolean = false,
                         /** The caller's cached [hint] disagreed with what this session read from the band (a slot that is not as cached). A table built from the hint is then in doubt: the caller flags the section. */
                         val hintMismatch: Boolean = false)

    /**
     * Writes [data] (checked first) to [slot], or with no slot to the slot holding an app of the same name, else the first free one.
     * A slot holding another app needs [force]. Throws on any failure; a partly written slot is ignored by the hub (its CRC fails).
     */
    fun install(files: BandFiles, data: ByteArray, slot: Int?, force: Boolean, pause: (Long) -> Unit = { Thread.sleep(it) },
                hint: List<Slot?>? = null, progress: (InstallProgress.Step) -> Unit = {}): Installed {
        val app = try { F3x.parse(data) } catch (e: F3x.F3xException) { throw InstallException("not a valid .f3x for this firmware: ${e.message}") }
        val n: Int; val old: Slot?; var table: List<Slot?>? = null; var scanned = false; var mismatch = false
        if (slot == null) {
            // An update of an app whose slot is already known (a cached table of this band): read just that slot and require the same name;
            // any doubt (no hint, new app, another app there now) falls back to reading all 16 slots.
            val known = hint?.takeIf { it.size == SLOTS }
            val guess = known?.let { chooseSlot(it, app.name) }?.takeIf { known[it]?.name == app.name }
            val probe = guess?.let { readSlot(files, it) }?.takeIf { it.name == app.name }
            if (guess != null && probe != null) {
                n = guess; old = probe; table = known; progress(InstallProgress.Step(InstallProgress.Phase.CHECK, 1, 1))
                mismatch = known[guess] != probe      // same name, other bytes: the cached table is wrong at least here
            }
            else {
                val scan = list(files, pause) { progress(InstallProgress.Step(InstallProgress.Phase.CHECK, it, SLOTS)) }
                n = chooseSlot(scan, app.name) ?: throw NoFreeSlotException(scan)
                old = scan[n]; table = scan; scanned = true
            }
        } else {
            slotPath(slot); old = readSlot(files, slot); n = slot; progress(InstallProgress.Step(InstallProgress.Phase.CHECK, 1, 1))
            // Not a fresh scan: only slot [n] was read now. The caller's hint carries the other slots as they were when it was read; [Installed.scanned] stays false.
            table = hint?.takeIf { it.size == SLOTS }
            mismatch = table != null && table[slot] != old
            if (old?.name != null && old.name != app.name && !force) throw InstallException("slot $n holds \"${old.name}\": use force to overwrite it")
        }
        writeChecked(files, slotPath(n), data, progress)
        val after = table?.toMutableList()?.also { it[n] = Slot(app.name, data.size, sha256(data), app.version) }
        return Installed(n, app.name, data.size, old?.name, after, scanned, mismatch)
    }

    fun remove(files: BandFiles, slot: Int): Slot? {
        val old = readSlot(files, slot)
        writeChecked(files, slotPath(slot), TOMBSTONE)
        return old
    }

    /** The five choices of a valid config (world clock, together, stress, steps, food; 0xff = none, 0xfe = original except world clock), as watch/tiles_cfg.py decodes them. */
    fun decodeTilesCfg(data: ByteArray): List<Int> {
        if (data.size != 13) throw InstallException("a tiles.cfg is exactly 13 bytes, this one has ${data.size}")
        if (!data.copyOfRange(0, 4).contentEquals("TIL1".toByteArray(Charsets.US_ASCII))) throw InstallException("tiles.cfg: bad magic")
        val crc = CRC32().apply { update(data, 0, 9) }.value
        val got = (0..3).fold(0L) { a, i -> a or ((data[9 + i].toLong() and 0xFF) shl (8 * i)) }
        if (got != crc) throw InstallException("tiles.cfg: bad CRC")
        val slots = (4..8).map { data[it].toInt() and 0xFF }
        if (!validTileChoices(slots)) throw InstallException("tiles.cfg: unsupported tile choice")
        return slots
    }

    fun validTileChoices(slots: List<Int>): Boolean =
        slots.size == TILE_COUNT && slots.withIndex().all { (i, value) ->
            value in 0 until SLOTS || value == TILE_NONE || (i > 0 && value == TILE_ORIGINAL)
        }

    /** The 13 bytes of a config for the five tiles (0..15, 0xff = none, 0xfe = original except world clock), as watch/tiles_cfg.py encode: "TIL1", the slots, CRC-32 of those 9 bytes little endian. */
    fun encodeTilesCfg(slots: List<Int>): ByteArray {
        if (slots.size != TILE_COUNT) throw InstallException("a tiles.cfg needs $TILE_COUNT slots")
        if (!validTileChoices(slots)) throw InstallException("tiles.cfg: unsupported tile choice")
        val body = "TIL1".toByteArray(Charsets.US_ASCII) + slots.map { it.toByte() }.toByteArray()
        val crc = CRC32().apply { update(body) }.value
        return body + ByteArray(4) { (crc shr (8 * it)).toByte() }
    }

    /** The 32 bytes of hub.ord for the installed apps in [slots] order (each 0..15, at most [HUB_ORDER_MAX], no repeats). */
    fun encodeHubOrder(slots: List<Int>): ByteArray {
        if (slots.size > HUB_ORDER_MAX || slots.any { it !in 0 until SLOTS } || slots.toSet().size != slots.size) throw InstallException("hub.ord: bad slot list")
        val body = ByteArray(4 + HUB_ORDER_MAX) { 0xFF.toByte() }
        "ORD1".toByteArray(Charsets.US_ASCII).copyInto(body)
        slots.forEachIndexed { i, s -> body[4 + i] = (HUB_KEY_INST + s).toByte() }
        return body
    }

    /** The slots of a valid hub.ord in order (keys of installed apps only; bundled-app keys are skipped), or null when the file is not a hub.ord. */
    fun decodeHubOrder(data: ByteArray?): List<Int>? {
        if (data == null || data.size != 4 + HUB_ORDER_MAX || String(data, 0, 4, Charsets.US_ASCII) != "ORD1") return null
        return (4 until data.size).map { data[it].toInt() and 0xFF }.takeWhile { it != 0xFF }.filter { it in HUB_KEY_INST until HUB_KEY_INST + SLOTS }.map { it - HUB_KEY_INST }.distinct()
    }

    fun writeHubOrder(files: BandFiles, slots: List<Int>) = writeChecked(files, HUB_ORDER, encodeHubOrder(slots))

    fun writeTilesCfg(files: BandFiles, data: ByteArray, progress: (InstallProgress.Step) -> Unit = {}): List<Int> {
        val slots = decodeTilesCfg(data)
        val existing = files.read(TILES_CFG, READ_LIMIT) { done, total -> progress(InstallProgress.Step(InstallProgress.Phase.CHECK, done, total)) }
        if (existing != null) {
            try { decodeTilesCfg(existing) }
            catch (_: InstallException) { throw InstallException("Existing tile settings are invalid or unsupported; nothing was written.") }
        }
        BandTileCapability.requireFor(files, slots)
        writeChecked(files, TILES_CFG, data, progress)
        return slots
    }

    /** The eight cells of a valid shortcuts.cfg (hub slot 0..15 or 0xff = empty): "SCT1", 8 cell bytes, CRC-32 of those 12 bytes little endian. */
    fun decodeShortcutsCfg(data: ByteArray): List<Int> {
        if (data.size != 16) throw InstallException("a shortcuts.cfg is exactly 16 bytes, this one has ${data.size}")
        if (!data.copyOfRange(0, 4).contentEquals("SCT1".toByteArray(Charsets.US_ASCII))) throw InstallException("shortcuts.cfg: bad magic")
        val crc = CRC32().apply { update(data, 0, 12) }.value
        val got = (0..3).fold(0L) { a, i -> a or ((data[12 + i].toLong() and 0xFF) shl (8 * i)) }
        if (got != crc) throw InstallException("shortcuts.cfg: bad CRC")
        val cells = (4..11).map { data[it].toInt() and 0xFF }
        if (cells.any { it !in 0..15 && it != SHORTCUT_NONE }) throw InstallException("shortcuts.cfg: slot byte out of range")
        return cells
    }

    fun encodeShortcutsCfg(cells: List<Int>): ByteArray {
        if (cells.size != SHORTCUT_COUNT) throw InstallException("a shortcuts.cfg needs $SHORTCUT_COUNT cells")
        if (cells.any { it !in 0 until SLOTS && it != SHORTCUT_NONE }) throw InstallException("shortcuts.cfg: slot out of range (0..${SLOTS - 1} or empty)")
        val body = "SCT1".toByteArray(Charsets.US_ASCII) + cells.map { it.toByte() }.toByteArray()
        val crc = CRC32().apply { update(body) }.value
        return body + ByteArray(4) { (crc shr (8 * it)).toByte() }
    }

    fun writeShortcutsCfg(files: BandFiles, data: ByteArray, progress: (InstallProgress.Step) -> Unit = {}): List<Int> { val cells = decodeShortcutsCfg(data); writeChecked(files, SHORTCUTS_CFG, data, progress); return cells }

    /** Writes the reply keyboard selection: a valid [ReplyKeyboard.encode] result or the None marker, nothing else (16 bytes, one fixed path). */
    fun writeKbdCfg(files: BandFiles, data: ByteArray) {
        if (ReplyKeyboard.decode(data) == null && !data.contentEquals(ReplyKeyboard.NONE_MARKER)) throw InstallException("kbd.cfg: not a valid selection")
        writeChecked(files, ReplyKeyboard.PATH, data)
    }

    /** What a failed write leaves behind, and how to recover (a partly written file fails its CRC, so the hub and tiles never run it). */
    fun afterFailedWrite(path: String) = "$path may now be empty or damaged (the earlier copy is overwritten); the hub and tiles ignore it. " +
        "Run the same command again. If writes keep failing, restart the band: an interrupted transfer can block later writes until it restarts."

    private fun writeChecked(files: BandFiles, path: String, data: ByteArray, progress: (InstallProgress.Step) -> Unit = {}) {
        try { files.write(path, data) { sent, total -> progress(InstallProgress.Step(InstallProgress.Phase.WRITE, sent, total)) } }
        catch (e: BandFiles.HubFolderMissing) { throw e }
        catch (e: BandFiles.WriteNotStarted) { throw InstallException("the band did not accept the write (${e.message}); nothing was sent and $path is untouched. Run the same command again.") }
        catch (e: java.io.IOException) { throw WriteFailed("transfer failed (${e.message}). " + afterFailedWrite(path)) }
        val back = try { files.read(path, READ_LIMIT) { done, total -> progress(InstallProgress.Step(InstallProgress.Phase.VERIFY, done, total)) } } catch (e: java.io.IOException) { throw WriteFailed("written but the read-back failed (${e.message}). " + afterFailedWrite(path)) }
        if (back?.contentEquals(data) != true) throw WriteFailed("$path on the band differs from what was sent. " + afterFailedWrite(path))
    }

    fun sha256(data: ByteArray): String = MessageDigest.getInstance("SHA-256").digest(data).joinToString("") { "%02x".format(it) }
}

/** The .f3x format of the toolkit (src/f3x/f3x.py parse): the same checks the hub makes before it loads an app. */
object F3x {
    class F3xException(message: String) : Exception(message)
    /** [version]: stamped by our builder in the reserved header bytes ([version]), null when the file has none. */
    data class App(val name: String, val imageSize: Int, val version: String? = null)

    private const val HEADER = 64
    private const val ICON = 64 * 32 + 64
    private const val MAX_IMAGE = 0x20000
    private const val MAX_RELOC = 0x2000
    val FW_ID: Long = CRC32().apply { update("R390XXU0AZA3".toByteArray(Charsets.US_ASCII)) }.value

    private fun u16(b: ByteArray, at: Int) = (b[at].toInt() and 0xFF) or ((b[at + 1].toInt() and 0xFF) shl 8)
    private fun u32(b: ByteArray, at: Int) = (0..3).fold(0L) { a, i -> a or ((b[at + i].toLong() and 0xFF) shl (8 * i)) }

    fun parse(data: ByteArray): App {
        if (data.size < HEADER) throw F3xException("too short")
        if (!data.copyOfRange(0, 4).contentEquals("F3X1".toByteArray(Charsets.US_ASCII)) || u16(data, 4) != 1 || u16(data, 6) != 0) throw F3xException("not an .f3x of version 1")
        if (u32(data, 8) != FW_ID) throw F3xException("built for another firmware (id %08x, expected %08x = R390XXU0AZA3)".format(u32(data, 8), FW_ID))
        val isz = u32(data, 12); val aoff = u32(data, 16); val rlen = u32(data, 20); val crc = u32(data, 24)
        if (!(isz in 16..MAX_IMAGE.toLong() && isz % 4 == 0L && rlen <= MAX_RELOC && aoff % 4 == 0L && aoff + 20 <= isz)) throw F3xException("sizes out of range")
        val expected = HEADER + ICON + isz + rlen
        if (data.size.toLong() != expected) throw F3xException("the file is ${data.size} bytes, the header says $expected")
        if (CRC32().apply { update(data, HEADER, data.size - HEADER) }.value != crc) throw F3xException("CRC mismatch: the file is damaged")
        val name = data.copyOfRange(28, 52)
        if (name[23] != 0.toByte() || name[0] == 0.toByte()) throw F3xException("bad name")
        val text = String(name, Charsets.US_ASCII).trimEnd('\u0000')
        if (text.any { it.code > 0x7e }) throw F3xException("bad name")
        return App(text, isz.toInt(), version(data))
    }

    private val VERSION = Regex("[0-9A-Za-z.+_-]{1,10}")

    /**
     * The app version stamped in the 12 reserved header bytes (offset 52): 'V', 1..10 characters of [VERSION], NUL padding.
     * Not covered by the CRC, ignored by the hub. Null when absent or malformed. Mirror of watch/f3x_version.py read.
     */
    fun version(data: ByteArray): String? {
        if (data.size < HEADER || data[52] != 'V'.code.toByte()) return null
        val field = data.copyOfRange(53, HEADER)
        val end = field.indexOf(0)
        if (end < 0 || (end until field.size).any { field[it] != 0.toByte() }) return null
        val text = String(field, 0, end, Charsets.US_ASCII)
        return text.takeIf { VERSION.matches(it) }
    }
}
