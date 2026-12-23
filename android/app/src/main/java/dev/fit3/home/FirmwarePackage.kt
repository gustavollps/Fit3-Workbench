package dev.fit3.home

import java.io.ByteArrayInputStream
import java.security.MessageDigest
import java.util.zip.CRC32
import java.util.zip.ZipInputStream

/**
 * A firmware package (FWD container) checked exactly as the PC does before it sends anything: the toolkit's `src/firmware/validate_fwd.py`
 * (container layout, every CRC-32, the stock updater's SHA-256, version R390XXU0AZA3, the catalogue of components, the main image header).
 * Nothing here touches the band. [validate] throws [FirmwareException] with a message fit to show on the first failed check.
 */
object FirmwarePackage {
    class FirmwareException(message: String) : Exception(message)

    const val VERSION = "R390XXU0AZA3"
    /** SHA-256 of the stock updater a package must carry (validate_fwd.py UPD_SHA). */
    const val UPDATER_SHA256 = "122d0946e0776e9e6b01b300da3be077f47fa97acd44ddf501c302518eb069e4"
    /** A package is about 18 MB (f3_flash.py MIN_SIZE / MAX_SIZE). */
    const val MIN_SIZE = 10L shl 20
    const val MAX_SIZE = 40L shl 20

    data class Info(val size: Int, val sha256: String, val components: Int, val known: FirmwareCatalog.Entry?)

    private fun u32(b: ByteArray, at: Int): Long {
        if (at < 0 || at + 4 > b.size) throw FirmwareException("the package is truncated (read past the end at $at)")
        return (0..3).fold(0L) { a, i -> a or ((b[at + i].toLong() and 0xFF) shl (8 * i)) }
    }
    private fun u16(b: ByteArray, at: Int): Int {
        if (at < 0 || at + 2 > b.size) throw FirmwareException("the package is truncated (read past the end at $at)")
        return (b[at].toInt() and 0xFF) or ((b[at + 1].toInt() and 0xFF) shl 8)
    }
    private fun crc(b: ByteArray, from: Int = 0, to: Int = b.size): Long = CRC32().apply { update(b, from, to - from) }.value
    private fun sha(b: ByteArray, from: Int = 0, to: Int = b.size): String =
        MessageDigest.getInstance("SHA-256").apply { update(b, from, to - from) }.digest().joinToString("") { "%02x".format(it) }
    private fun cString(b: ByteArray, from: Int, to: Int): String {
        var end = from; while (end < to && b[end] != 0.toByte()) end++
        return String(b, from, end - from, Charsets.ISO_8859_1)
    }
    private fun need(ok: Boolean, what: String) { if (!ok) throw FirmwareException("check failed: $what") }

    /** [updaterSha] is a parameter only so tests can build a small package; the app always uses [UPDATER_SHA256]. */
    fun validate(b: ByteArray, updaterSha: String = UPDATER_SHA256, sizeLimits: Boolean = true, progress: (done: Int, total: Int) -> Unit = { _, _ -> }): Info {
        if (sizeLimits) need(b.size in MIN_SIZE..MAX_SIZE, "size ${b.size} bytes is not a firmware package (expected ${MIN_SIZE shr 20} to ${MAX_SIZE shr 20} MB)")
        need(b.size >= 92, "file too short")
        need(u32(b, 0) == 0x7e5a5a60L, "FWD magic")
        need(cString(b, 4, 68) == VERSION && u32(b, 72) == 2L, "source version $VERSION, flags 2")
        val hdr = u32(b, 76); val upd = u32(b, 80); val off = u32(b, 84); val size = u32(b, 88)
        need(hdr == 92L && upd > 0 && upd <= 0x38000 && off == hdr + upd + 4 && size >= 80 && off + size + 4 == b.size.toLong(), "container layout (header/updater/packet offsets)")
        val updEnd = (off - 4).toInt(); val o = off.toInt(); val sz = size.toInt()
        need(crc(b, hdr.toInt(), updEnd) == u32(b, updEnd), "updater CRC32")
        need(crc(b, o, o + sz) == u32(b, o + sz), "packet CRC32")
        need(sha(b, hdr.toInt(), updEnd) == updaterSha, "updater is the stock updater (SHA-256)")
        val p = b.copyOfRange(o, o + sz)
        need(u32(p, 0) == 0x7e5a5a5aL && p[69] == 0x18.toByte(), "packet magic / format byte")
        need(cString(p, 4, 68) == VERSION, "target version $VERSION")
        val n = p[70].toInt() and 0xFF; val end = 80 + n * 128
        need(end + 4 <= p.size && crc(p, 0, end) == u32(p, end), "component catalogue CRC32 ($n components)")
        var cur = end + 4L; var fw = 0L; var res = 0L; var mains = 0; val seen = HashSet<String>()
        for (i in 0 until n) {
            progress(i, n)
            val e = 80 + i * 128; val kind = u16(p, e); val attr = u16(p, e + 2); val start = u32(p, e + 4); val stored = u32(p, e + 8)
            val path = try { Charsets.UTF_8.newDecoder().onMalformedInput(java.nio.charset.CodingErrorAction.REPORT).decode(java.nio.ByteBuffer.wrap(cString(p, e + 12, e + 128).toByteArray(Charsets.ISO_8859_1))).toString() }
                catch (_: java.nio.charset.CharacterCodingException) { throw FirmwareException("check failed: component $i path is not UTF-8") }
            val layoutOk = start == cur && stored > 0 && start + stored + 4 <= p.size && seen.add(path.lowercase()) &&
                ((kind == 0 && attr == 0x34) || ((kind == 1 || kind == 4 || kind == 7) && attr == 0x74))
            need(layoutOk, "component $i ($path): layout, duplicate path or kind/attribute")
            val raw = unzipFirst(p, start.toInt(), stored.toInt(), "component $i ($path)")
            need(crc(raw) == u32(p, (start + stored).toInt()), "component $i ($path): stored CRC32")
            if (kind == 1) {
                mains++
                need(raw.size >= 0x1010, "main image ($path) is too short")
                val len = u32(raw, 0x100c)
                need(len in 0x1010..raw.size.toLong(), "main image ($path): bad size field")
                val nm = raw.copyOf(len.toInt()); for (k in 0..3) nm[k] = 0xFF.toByte(); for (k in 0x1000 until 0x1010) nm[k] = 0
                need(u32(raw, 0x1000) == 0x11223344L && u32(raw, 0x1004) == 0xdeaddeadL && crc(nm) == u32(raw, 0x1008), "main image header + CRC32 ($path)")
            }
            if (kind != 0) fw += raw.size else res += raw.size
            cur = start + stored + 4
        }
        progress(n, n)
        need(cur == p.size.toLong() && mains == 1 && fw == u32(p, 72) && res == u32(p, 76), "no gaps; one main image; sizes match the header")
        val digest = sha(b)
        return Info(b.size, digest, n, FirmwareCatalog.byHash(digest))
    }

    /** The first entry of a ZIP kept in [p] at [start] (length [stored]); the ZIP reader verifies the member's own CRC-32. */
    private fun unzipFirst(p: ByteArray, start: Int, stored: Int, what: String): ByteArray {
        try {
            ZipInputStream(ByteArrayInputStream(p, start, stored)).use { z ->
                z.nextEntry ?: throw FirmwareException("$what: empty ZIP")
                return z.readBytes()
            }
        } catch (e: FirmwareException) { throw e } catch (e: Exception) { throw FirmwareException("$what: ZIP is damaged (${e.message})") }
    }
}

/**
 * Known firmware packages, identified by SHA-256 of the uploaded file.
 * Packages contain Samsung firmware. Public releases bundle stock and the latest custom package; other builds may require a user-supplied file.
 * [Entry.patched] identifies packages carrying Application Hub and Bluetooth patches.
 */
object FirmwareCatalog {
    data class Entry(val file: String, val sha256: String, val size: Int, val summary: String, val patched: Boolean)

    val ENTRIES = listOf(
        Entry("fit3-firmware-v1.3.bin", "50bfcdaee0ddc77e5bd73a7ab88fd533cb2e72b0e2290d27a2cf59d7659bdf80", 18_273_520, "v1.3: v1.2 plus the caller name on the call screen (WhatsApp and phone calls)", true),
        Entry("fit3-firmware-v1.2.bin", "c58f47c331981be0c56b031438ce54e58f0b0a724526befe9f2ec77ffc695d18", 18_272_617, "v1.2: v1.1 plus the Write reply row for a keyboard app", true),
        Entry("fit3-firmware-v1.1.bin", "10d24488bfdc4040f6566f8375695cc2124cfb5865d5877d1e5d401e3a756c3c", 18_270_883, "v1.1: Hub, original tiles, native Music, GPS pin, WhatsApp actions", true),
        Entry("stock-aza3.bin", "25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a", 0, "Original Samsung R390XXU0AZA3: removes the Hub and the Bluetooth patches", false),
    )

    fun byHash(sha256: String): Entry? = ENTRIES.firstOrNull { it.sha256 == sha256.lowercase() }

    /** A verified OTA file authorizes installation only for the currently selected, fully checked version. */
    fun verifiedSelectionMatches(selected: Int, verifiedSha256: String?, checking: Boolean): Boolean =
        !checking && verifiedSha256 != null && ENTRIES.getOrNull(selected)?.sha256 == verifiedSha256
}
