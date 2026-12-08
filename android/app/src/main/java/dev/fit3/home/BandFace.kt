package dev.fit3.home

import android.content.Context
import android.graphics.Bitmap
import java.io.File

/**
 * The band's current watch face as a picture, for the Band tab. Read only. The firmware keeps its face list in `/user/wf/wf_manager.cfg`
 * (u32 LE count, then the current face id) and each installed face in the folder `/user/wf/SM-R390_<id>_256x402/`, whose `preview.bin`
 * holds one raster per style: header `u16 width, u16 height, u16 format, u16 0, u32 payload`, then the pixels (format 0x82 = RGB565 LE,
 * 0x80 = RGB565 + alpha byte, 0x88 = 256-entry BGRA palette + 8-bit indices), the same container the Fit3-App decodes.
 * The active style is unknown. The first raster is the best available preview; it can differ from the live, customized face.
 */
object BandFace {
    const val MANAGER = "/user/wf/wf_manager.cfg"
    const val LIMIT = 1 shl 20
    private const val FILE = "band-face.png"
    private const val META = "band-face.id"
    private const val CACHE_VERSION = "band-face.preview-version"
    private const val VERSION = "2"
    /** Look at the band's face list at most this often when a picture is already cached. */
    const val MAX_AGE_MS = 24L * 3600 * 1000
    /** The big preview file is read again only when the face id changed or the picture is older than this (the first raster depends on the face package, not on the live customization). */
    const val PREVIEW_MAX_AGE_MS = 7L * 24 * 3600 * 1000

    class Frame(val width: Int, val height: Int, val argb: IntArray)

    /** The current face id from the manager file; null when the file is too short or the id is not a plausible face id. */
    fun currentId(manager: ByteArray): Int? {
        if (manager.size < 8) return null
        val id = u32(manager, 4)
        return if (id in 1..99999) id.toInt() else null
    }

    fun previewPath(id: Int) = "/user/wf/SM-R390_%05d_256x402/preview.bin".format(id)

    /** The first raster of a `preview.bin`; throws IllegalArgumentException for anything malformed. */
    fun decodeFirst(bytes: ByteArray): Frame = decode(bytes, 0)

    /** Raster number [index] (clamped to the last one present). */
    fun decode(bytes: ByteArray, index: Int): Frame {
        var base = 0
        for (n in 0 until index) {
            if (bytes.size < base + 12) break
            val next = base + 12 + u32(bytes, base + 8)
            if (next + 12 > bytes.size) break
            base = next.toInt()
        }
        require(bytes.size >= base + 12) { "preview too short" }
        val width = u16(bytes, base); val height = u16(bytes, base + 2); val format = u16(bytes, base + 4)
        require(width in 1..512 && height in 1..512 && u16(bytes, base + 6) == 0) { "invalid preview size" }
        val payload = u32(bytes, base + 8)
        val expected = when (format) { 0x82 -> width * height * 2; 0x80 -> width * height * 3; 0x88 -> 1024 + width * height; else -> throw IllegalArgumentException("unsupported preview format") }
        require(payload >= expected && base + 12L + payload <= bytes.size) { "truncated preview" }
        val start = base + 12
        val pixels = IntArray(width * height) { i ->
            if (format == 0x88) {
                val e = start + (bytes[start + 1024 + i].toInt() and 255) * 4
                ((bytes[e + 3].toInt() and 255) shl 24) or ((bytes[e + 2].toInt() and 255) shl 16) or ((bytes[e + 1].toInt() and 255) shl 8) or (bytes[e].toInt() and 255)
            } else {
                val p = start + i * if (format == 0x80) 3 else 2
                val v = u16(bytes, p); val r = (v ushr 11) and 31; val g = (v ushr 5) and 63; val b = v and 31
                val a = if (format == 0x80) bytes[p + 2].toInt() and 255 else 255
                (a shl 24) or (((r shl 3) or (r ushr 2)) shl 16) or (((g shl 2) or (g ushr 4)) shl 8) or ((b shl 3) or (b ushr 2))
            }
        }
        return Frame(width, height, pixels)
    }

    /** The face list file, or the band's refusal. */
    private fun readManager(files: BandFiles): ByteArray = files.read(MANAGER, 64 * 1024) ?: throw BandFiles.BandException("no face list on the band")

    private fun readPreview(files: BandFiles, manager: ByteArray, progress: (Int) -> Unit): Pair<Int, Frame> {
        val id = currentId(manager) ?: throw BandFiles.BandException("the band's face list has no current face")
        progress(10)
        val preview = files.read(previewPath(id), LIMIT) { done, total -> if (total > 0) progress(10 + minOf(done, total) * 89 / total) } ?: throw BandFiles.BandException("no preview for face $id on the band")
        return id to decodeFirst(preview)
    }

    /** Blocking, in one band session: the current face id and its decoded first preview. */
    fun read(files: BandFiles, progress: (Int) -> Unit = {}): Pair<Int, Frame> {
        progress(0)
        return readPreview(files, readManager(files), progress)
    }

    /** True when the cached picture is of face [id], was made by this version and the preview file was read less than [PREVIEW_MAX_AGE_MS] ago (the age of the `band-face.preview-version` file, written only by a real read): the preview need not be read again. */
    internal fun previewStillValid(cachedId: Int?, id: Int, version: String?, ageMs: Long) =
        cachedId == id && version == VERSION && ageMs in 0 until PREVIEW_MAX_AGE_MS

    /**
     * Keeps the picture of the band's current face in the app's files. Returns the face id. The face list (a few bytes) is always read. With
     * [reuseUnchanged] (the automatic daily check) the preview file, the large read, is skipped while the id equals the cached picture's and the picture is
     * from this version and younger than [PREVIEW_MAX_AGE_MS]; a user-requested refresh leaves it false and always reads the preview.
     */
    fun refresh(context: Context, files: BandFiles, reuseUnchanged: Boolean = false): Int {
        val picture = File(context.filesDir, FILE)
        val cachedId = runCatching { File(context.filesDir, META).readText().trim().toInt() }.getOrNull()
        val version = runCatching { File(context.filesDir, CACHE_VERSION).readText() }.getOrNull()
        BandLink.reportProgress(0)
        val manager = readManager(files)
        val current = currentId(manager)
        if (reuseUnchanged && picture.exists() && current != null && previewStillValid(cachedId, current, version, System.currentTimeMillis() - File(context.filesDir, CACHE_VERSION).lastModified())) {
            picture.setLastModified(System.currentTimeMillis())     // checked now: the next look is a day away
            return current
        }
        val (id, frame) = readPreview(files, manager, BandLink::reportProgress)
        val bmp = Bitmap.createBitmap(frame.argb, frame.width, frame.height, Bitmap.Config.ARGB_8888)
        val tmp = File(context.filesDir, "$FILE.tmp")
        tmp.outputStream().use { bmp.compress(Bitmap.CompressFormat.PNG, 100, it) }
        File(context.filesDir, META).writeText(id.toString())
        check(tmp.renameTo(File(context.filesDir, FILE))) { "could not save face preview" }
        File(context.filesDir, CACHE_VERSION).writeText(VERSION)
        return id
    }

    /** The face id of the stored picture, null when there is none. */
    fun cachedId(context: Context): Int? = runCatching { File(context.filesDir, META).readText().trim().toInt() }.getOrNull()

    fun cached(context: Context): Bitmap? = runCatching { File(context.filesDir, FILE).takeIf { it.exists() }?.let { android.graphics.BitmapFactory.decodeFile(it.path) } }.getOrNull()
    fun cacheAgeMs(context: Context): Long {
        val version = runCatching { File(context.filesDir, CACHE_VERSION).readText() }.getOrNull()
        return File(context.filesDir, FILE).let { if (version == VERSION && it.exists()) System.currentTimeMillis() - it.lastModified() else Long.MAX_VALUE }
    }

    private fun u16(b: ByteArray, p: Int) = (b[p].toInt() and 255) or ((b[p + 1].toInt() and 255) shl 8)
    private fun u32(b: ByteArray, p: Int) = u16(b, p).toLong() or (u16(b, p + 2).toLong() shl 16)
}
