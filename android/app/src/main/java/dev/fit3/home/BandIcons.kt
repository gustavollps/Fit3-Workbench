package dev.fit3.home

import android.content.Context
import android.graphics.Bitmap

/**
 * The icon of a band app, read from the bundled .f3x itself: every app carries a 64 x 64 four-bit icon (a 16-colour palette of B,G,R,A bytes, then the
 * pixels, high nibble first) after its 64-byte header. Used for apps that have no packaged illustration (the test apps), so no app lacks an icon.
 */
object BandIcons {
    private const val HEADER = 64
    private const val SIDE = 64
    private const val ICON = 64 + SIDE * SIDE / 2

    /** ARGB pixels (64 x 64), or null when [f3x] is too short or is not an .f3x. */
    fun argb(f3x: ByteArray): IntArray? {
        if (f3x.size < HEADER + ICON || String(f3x, 0, 4, Charsets.US_ASCII) != "F3X1") return null
        return argb(f3x, HEADER)
    }

    /** The icon block alone (palette + pixels, [ICON] bytes: assets/f3x/icons/<stem>.icon of an unbundled app), or null when it has another size. */
    fun argbOfIcon(block: ByteArray): IntArray? = if (block.size == ICON) argb(block, 0) else null

    private fun argb(f3x: ByteArray, base: Int): IntArray {
        val palette = IntArray(16) { i ->
            val o = base + i * 4
            (f3x[o + 3].toInt() and 0xFF shl 24) or (f3x[o + 2].toInt() and 0xFF shl 16) or (f3x[o + 1].toInt() and 0xFF shl 8) or (f3x[o].toInt() and 0xFF)
        }
        return IntArray(SIDE * SIDE) { i ->
            val b = f3x[base + 64 + i / 2].toInt() and 0xFF
            palette[if (i % 2 == 0) b shr 4 else b and 15]
        }
    }

    private val cache = HashMap<String, Bitmap?>()

    /** The bundled app's icon (cached by file and hash), or null when it cannot be read. UI thread; the files are small. */
    @Synchronized fun bitmap(ctx: Context, e: BandApps.Entry, catalog: BandAppUpdates.Snapshot = BandAppUpdates.load(ctx)): Bitmap? = cache.getOrPut(e.file + e.sha256) {
        if (!catalog.hasBytes(e)) return@getOrPut runCatching { ctx.assets.open("${BandApps.ASSET_DIR}/icons/${e.file.removeSuffix(".f3x")}.icon").use { it.readBytes() } }.getOrNull()
            ?.let { argbOfIcon(it) }?.let { Bitmap.createBitmap(it, SIDE, SIDE, Bitmap.Config.ARGB_8888) }
        val data = runCatching { catalog.bytes(e, ctx.assets) }.getOrNull() ?: return@getOrPut null
        argb(data)?.let { Bitmap.createBitmap(it, SIDE, SIDE, Bitmap.Config.ARGB_8888) }
    }
}
