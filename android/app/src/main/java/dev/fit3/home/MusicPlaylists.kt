package dev.fit3.home

import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

/** Bounded shared playlist file, as parsed by watch/musiclists.h. */
object MusicPlaylists {
    const val PATH = "/user/musiclists.bin"
    const val MAX_BYTES = 40960
    const val MAX_LISTS = 16
    const val MAX_SONGS = 255
    data class Entry(val slot: Int, val hash1: Int, val hash2: Int)
    data class ListEntry(val name: String, val songs: List<Entry>)

    fun fingerprint(slot: Int, prefix: ByteArray): Entry {
        require(slot in 0 until MusicTransfer.SLOTS && prefix.isNotEmpty())
        fun hash(seed: Int): Int {
            var h = seed
            for (b in prefix.take(4096)) h = (h xor (b.toInt() and 255)) * 16777619
            return h
        }
        return Entry(slot, hash(0x811c9dc5.toInt()), hash(0x9e3779b9.toInt()))
    }

    fun encode(lists: List<ListEntry>): ByteArray {
        require(lists.size <= MAX_LISTS && lists.map { it.name.lowercase() }.distinct().size == lists.size) { "Too many playlists or duplicate names" }
        val out = ByteArrayOutputStream()
        out.write(byteArrayOf(70, 51, 80, 76, 1, lists.size.toByte(), 0, 0))
        for (list in lists) {
            val name = list.name.trim()
            require(name.isNotEmpty() && name.length <= 31 && name.all { it.code in 32..126 }) { "Use 1–31 English letters, numbers or symbols for the playlist name" }
            require(list.songs.size <= MAX_SONGS && list.songs.map { it.slot }.distinct().size == list.songs.size) { "Invalid playlist songs" }
            val bytes = name.toByteArray(Charsets.US_ASCII)
            out.write(bytes); out.write(ByteArray(32 - bytes.size))
            out.write(list.songs.size and 255); out.write(list.songs.size shr 8)
            for (entry in list.songs) {
                require(entry.slot in 0 until MusicTransfer.SLOTS)
                out.write(entry.slot)
                out.write(ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putInt(entry.hash1).putInt(entry.hash2).array())
            }
        }
        val body = out.toByteArray()
        require(body.size + 4 <= MAX_BYTES) { "Playlists are too large for the band" }
        val crc = CRC32().apply { update(body) }.value.toInt()
        out.write(ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putInt(crc).array())
        return out.toByteArray()
    }

    fun decode(bytes: ByteArray): List<ListEntry> {
        require(bytes.size in 12..MAX_BYTES) { "Invalid playlist file length" }
        val buffer = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        require(buffer.int == 0x4c503346 && buffer.get().toInt() == 1) { "Unsupported playlist file" }
        val count = buffer.get().toInt() and 255
        require(count <= MAX_LISTS && buffer.short.toInt() == 0) { "Invalid playlist header" }
        val expected = ByteBuffer.wrap(bytes, bytes.size - 4, 4).order(ByteOrder.LITTLE_ENDIAN).int
        val crc = CRC32().apply { update(bytes, 0, bytes.size - 4) }.value.toInt()
        require(crc == expected) { "Playlist file is damaged" }
        val lists = mutableListOf<ListEntry>()
        repeat(count) {
            require(buffer.position() + 34 <= bytes.size - 4) { "Truncated playlist" }
            val nameBytes = ByteArray(32).also(buffer::get)
            val end = nameBytes.indexOf(0).takeIf { it >= 0 } ?: 32
            require(end in 1..31 && nameBytes.take(end).all { it.toInt() in 32..126 } && nameBytes.drop(end).all { it.toInt() == 0 }) { "Invalid playlist name" }
            val name = String(nameBytes, 0, end, Charsets.US_ASCII)
            val n = buffer.short.toInt() and 65535
            require(n <= MAX_SONGS && buffer.position() + n * 9 <= bytes.size - 4) { "Truncated playlist songs" }
            val songs = (0 until n).map { Entry(buffer.get().toInt() and 255, buffer.int, buffer.int) }
            require(songs.all { it.slot in 0 until MusicTransfer.SLOTS } && songs.map { it.slot }.distinct().size == songs.size) { "Invalid playlist songs" }
            lists += ListEntry(name, songs)
        }
        require(buffer.position() == bytes.size - 4 && lists.map { it.name.lowercase() }.distinct().size == lists.size) { "Invalid playlist data" }
        return lists
    }

    /** [progress] 0..100: the write is the first half, the read-back the second. */
    fun writeVerified(files: BandFiles, lists: List<ListEntry>, progress: (Int) -> Unit = {}) {
        val data = encode(lists)
        files.write(PATH, data) { done, total -> if (total > 0) progress((done.toLong() * 50 / total).toInt()) }
        check(files.read(PATH, MAX_BYTES) { done, total -> if (total > 0) progress(50 + (done.toLong() * 50 / total).toInt()) }?.contentEquals(data) == true) { "Playlist verification failed" }
    }
}
