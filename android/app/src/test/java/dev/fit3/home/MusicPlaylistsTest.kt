package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class MusicPlaylistsTest {
    @Test fun roundTripAndFingerprint() {
        val prefix = ByteArray(4096) { it.toByte() }
        val first = MusicPlaylists.fingerprint(4, prefix)
        val second = MusicPlaylists.fingerprint(9, "song".toByteArray())
        val lists = listOf(MusicPlaylists.ListEntry("Favorites", listOf(first, second)), MusicPlaylists.ListEntry("Other", emptyList()))
        assertEquals(lists, MusicPlaylists.decode(MusicPlaylists.encode(lists)))
        assertNotEquals(first.hash1, MusicPlaylists.fingerprint(4, prefix.apply { this[4000] = 1 }).hash1)
    }
    @Test fun corruptionAndDuplicateSlotsAreRejected() {
        val entry = MusicPlaylists.fingerprint(1, byteArrayOf(1, 2, 3))
        val bytes = MusicPlaylists.encode(listOf(MusicPlaylists.ListEntry("A", listOf(entry))))
        bytes[10] = (bytes[10].toInt() xor 1).toByte()
        assertThrows(IllegalArgumentException::class.java) { MusicPlaylists.decode(bytes) }
        assertThrows(IllegalArgumentException::class.java) { MusicPlaylists.encode(listOf(MusicPlaylists.ListEntry("A", listOf(entry, entry)))) }
        assertThrows(IllegalArgumentException::class.java) { MusicPlaylists.decode(bytes.copyOf(10)) }
    }
    @Test fun boundedAndValidNames() {
        assertThrows(IllegalArgumentException::class.java) { MusicPlaylists.encode(listOf(MusicPlaylists.ListEntry("é", emptyList()))) }
        assertThrows(IllegalArgumentException::class.java) { MusicPlaylists.encode((0..16).map { MusicPlaylists.ListEntry("List $it", emptyList()) }) }
        assertEquals(emptyList<MusicPlaylists.ListEntry>(), MusicPlaylists.decode(MusicPlaylists.encode(emptyList())))
    }
}
