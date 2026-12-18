package dev.fit3.home

/**
 * Read-only: one file from the band, by path (`scripts/band-install read /user/mapapp.txt`). Only what [BandFiles.read] accepts
 * (under /user/, plus [BandFiles.READ_ONLY]); nothing is written to the band. The raw bytes go to [save] (the app's files/bandread/);
 * the task result carries the text inline, or a hex dump of the start when the file is binary.
 */
object BandFileRead {
    const val LIMIT = 4 shl 20
    const val INLINE_TEXT = 6000
    const val INLINE_HEX = 256

    fun allowed(path: String) = path.length <= 120 && path.all { it.code in 0x21..0x7e } && (BandFiles.readable(path) || BandFiles.probeReadable(path)) && ".." !in path

    fun read(files: BandFiles, path: String, save: (String, ByteArray) -> Unit, progress: (Int, Int) -> Unit = { _, _ -> }): String {
        val data = files.read(path, LIMIT, progress) ?: throw BandFiles.BandException("no file $path on the band")
        save(path.substringAfterLast('/').ifEmpty { "file" }, data)
        return "read $path: ${data.size} bytes, sha256 ${BandInstall.sha256(data).take(16)}\n" + render(data)
    }

    /** Text (printable ASCII, tab, CR, LF; a trailing NUL padding is ignored) up to [INLINE_TEXT] bytes, else a hex dump of the first [INLINE_HEX]. */
    fun render(data: ByteArray): String {
        var end = data.size
        while (end > 0 && data[end - 1].toInt() == 0) end--
        if (end == 0) return if (data.isEmpty()) "(empty)" else "(all zero bytes)"
        val text = (0 until end).all { val c = data[it].toInt() and 0xFF; c in 0x20..0x7e || c == 9 || c == 10 || c == 13 }
        if (text) {
            val shown = minOf(end, INLINE_TEXT)
            return String(data, 0, shown, Charsets.ISO_8859_1) + if (end > shown) "\n(+${end - shown} more bytes in the app's files/bandread/)" else ""
        }
        val n = minOf(data.size, INLINE_HEX)
        val hex = (0 until n step 16).joinToString("\n") { o ->
            "%06x  ".format(o) + (o until minOf(o + 16, n)).joinToString(" ") { "%02x".format(data[it]) }
        }
        return "binary:\n$hex" + if (data.size > n) "\n(+${data.size - n} more bytes in the app's files/bandread/)" else ""
    }
}
