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
    private const val STOCK = "/nand/system/wf"
    /** One decoded picture per face id in this folder (the folder name carries the decoder version, so an older decoder's pictures are ignored). */
    private const val DIR = "band-faces-v2"
    /** The id of the picture shown; its modification time is the last successful check of the band. */
    private const val META = "band-face.id"
    /** Pictures of the most recent faces kept, so switching back to a face used before needs no download. */
    const val MAX_CACHED = 20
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
    private fun readManager(files: BandFiles): ByteArray = files.read(MANAGER, 64 * 1024) ?: throw NoFaceList()

    /** The band has no `wf_manager.cfg` (a reset band showing a stock face): the active face is unknowable, so no preview is shown. */
    class NoFaceList(message: String = "no face list on the band") : BandFiles.BandException(message)

    const val UNREGISTERED = "Unable to load the watchface. The band has not registered it in the known register yet."
    const val CUSTOM_IMAGES = "Custom images are not shown."
    /** The face id the band reports for the photo face (measured 2026-12-17); its folder `/nand/system/wf/album` has no `setting.bin`, so it cannot be matched by text. */
    const val ALBUM_ID = 254

    private fun readPreview(files: BandFiles, manager: ByteArray, progress: (Int) -> Unit): Pair<Int, Frame> {
        val id = currentId(manager) ?: throw BandFiles.BandException("the band's face list has no current face")
        progress(10)
        val preview = files.read(previewPath(id), LIMIT) { done, total -> if (total > 0) progress(10 + minOf(done, total) * 89 / total) } ?: stockPreview(files, id, progress) ?: throw NoFaceList("no preview for face $id on the band")
        return id to decodeFirst(preview)
    }

    /** The stock faces are `/nand/system/wf/wf1..wf6`; each `setting.bin` carries `SM-R390_<id>_256x402` as text. Returns the preview of the one for [id]; the photo face ([ALBUM_ID]) is the stock picture of `album`, never the user's photo. */
    private fun stockPreview(files: BandFiles, id: Int, progress: (Int) -> Unit): ByteArray? {
        for (n in 1..6) {
            val setting = files.read("$STOCK/wf$n/setting.bin", 1024) ?: continue
            if (stockMatches(setting, id)) return files.read("$STOCK/wf$n/preview.bin", LIMIT) { done, total -> if (total > 0) progress(10 + minOf(done, total) * 89 / total) }
        }
        return if (id == ALBUM_ID) files.read("$STOCK/album/preview.bin", LIMIT) { done, total -> if (total > 0) progress(10 + minOf(done, total) * 89 / total) } else null
    }

    internal fun stockMatches(setting: ByteArray, id: Int) = Regex("SM-R390_0*${id}_").containsMatchIn(String(setting, Charsets.ISO_8859_1))

    /** Blocking, in one band session: the current face id and its decoded first preview. */
    fun read(files: BandFiles, progress: (Int) -> Unit = {}): Pair<Int, Frame> {
        progress(0)
        return readPreview(files, readManager(files), progress)
    }

    private fun faceFile(context: Context, id: Int) = File(File(context.filesDir, DIR), "%05d.png".format(id))

    /** True when a picture of the face is cached and its preview was read less than [PREVIEW_MAX_AGE_MS] ago (the file's modification time; a negative age is not trusted). */
    internal fun previewStillValid(cached: Boolean, ageMs: Long) = cached && ageMs in 0 until PREVIEW_MAX_AGE_MS

    /** Deletes all but the [keep] most recently read pictures in [dir]; the picture of [shownId] is never deleted. */
    internal fun prune(dir: File, keep: Int = MAX_CACHED, shownId: Int? = null) {
        val shown = shownId?.let { "%05d.png".format(it) }
        dir.listFiles { f -> f.name.endsWith(".png") }.orEmpty().filter { it.name != shown }
            .sortedByDescending { it.lastModified() }.drop(keep - if (shown != null) 1 else 0).forEach { it.delete() }
    }

    /**
     * Keeps pictures of the band's faces in the app's files (up to [MAX_CACHED], one per face id) and marks the current face as the one shown. Returns the face
     * id. The face list (a few bytes) is always read. With [reuseUnchanged] the large preview file is skipped when a picture of the current face is cached and
     * younger than [PREVIEW_MAX_AGE_MS], so a face used before is not downloaded again; without it the preview is always read. A failure leaves the picture
     * shown so far in place.
     */
    fun refresh(context: Context, files: BandFiles, reuseUnchanged: Boolean = false): Int {
        BandLink.reportProgress(0)
        val manager = readManager(files)
        val current = currentId(manager)
        if (reuseUnchanged && current != null) {
            val cached = faceFile(context, current)
            if (previewStillValid(cached.exists(), System.currentTimeMillis() - cached.lastModified())) {
                File(context.filesDir, META).writeText(current.toString())      // checked now: the next look is a day away
                return current
            }
        }
        val (id, frame) = readPreview(files, manager, BandLink::reportProgress)
        val bmp = Bitmap.createBitmap(frame.argb, frame.width, frame.height, Bitmap.Config.ARGB_8888)
        val target = faceFile(context, id)
        target.parentFile!!.mkdirs()
        val tmp = File(target.parentFile, "${target.name}.tmp")
        tmp.outputStream().use { bmp.compress(Bitmap.CompressFormat.PNG, 100, it) }
        check(tmp.renameTo(target)) { "could not save face preview" }
        File(context.filesDir, META).writeText(id.toString())
        prune(target.parentFile!!, MAX_CACHED, id)
        return id
    }

    /** The face id of the picture shown, null when there is none. */
    fun cachedId(context: Context): Int? = runCatching { File(context.filesDir, META).readText().trim().toInt() }.getOrNull()

    fun cached(context: Context): Bitmap? = runCatching { cachedId(context)?.let { faceFile(context, it) }?.takeIf { it.exists() }?.let { android.graphics.BitmapFactory.decodeFile(it.path) } }.getOrNull()
    /** Time since the band's face was last checked successfully; huge when no picture is shown. */
    fun cacheAgeMs(context: Context): Long {
        val shown = cachedId(context)?.let { faceFile(context, it) }
        return if (shown != null && shown.exists()) System.currentTimeMillis() - File(context.filesDir, META).lastModified() else Long.MAX_VALUE
    }

    private fun u16(b: ByteArray, p: Int) = (b[p].toInt() and 255) or ((b[p + 1].toInt() and 255) shl 8)
    private fun u32(b: ByteArray, p: Int) = u16(b, p).toLong() or (u16(b, p + 2).toLong() shl 16)
}
