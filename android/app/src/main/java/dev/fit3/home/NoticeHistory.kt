package dev.fit3.home

/**
 * Read-only probe of the band's notice history (`/nand/user/notice_history_data.txt`, records of 0x568 bytes, the `seq_id` of a notice at +0x124
 * according to the firmware decompilation, docs/band-data-paths.md). Nothing is written to the band; the raw file is handed to [save].
 */
object NoticeHistory {
    const val RECORD = 0x568
    private val PATHS = listOf("/user/notice_history_data.txt", "/nand/user/notice_history_data.txt")

    fun read(files: BandFiles, save: (String, ByteArray) -> Unit): String {
        val notFound = mutableListOf<String>()
        for (path in PATHS) {
            val data = files.read(path, 1 shl 20)
            if (data == null) { notFound += path; continue }
            save("notice_history_data.txt", data)
            return "read $path: ${data.size} bytes, sha256 ${BandInstall.sha256(data).take(16)}\n" + summarize(data) + (if (notFound.isEmpty()) "" else "\n(not found: ${notFound.joinToString()})")
        }
        throw BandFiles.BandException("no notice history on the band (tried ${PATHS.joinToString()})")
    }

    private fun le32(b: ByteArray, at: Int) = ((b[at].toLong() and 0xFF) or ((b[at + 1].toLong() and 0xFF) shl 8) or ((b[at + 2].toLong() and 0xFF) shl 16) or ((b[at + 3].toLong() and 0xFF) shl 24))

    /** One line per record: index, type byte, the u32 at +0x118 and +0x124, and the first printable runs (at most 3, 24 characters each). */
    fun summarize(data: ByteArray, maxRecords: Int = 24): String {
        val n = data.size / RECORD
        val sb = StringBuilder("records=$n rest=${data.size % RECORD}")
        for (i in maxOf(0, n - maxRecords) until n) {
            val o = i * RECORD
            val rec = data.copyOfRange(o, o + RECORD)
            val runs = Regex("[\\x20-\\x7e]{4,}").findAll(String(rec, Charsets.ISO_8859_1)).map { it.value.take(24) }.take(3).toList()
            sb.append("\n#%d type=%02x/%02x +118=%d +124=%d %s".format(i, rec[0], rec[1], le32(rec, 0x118), le32(rec, 0x124), runs.joinToString(" | ")))
        }
        return sb.toString()
    }
}
