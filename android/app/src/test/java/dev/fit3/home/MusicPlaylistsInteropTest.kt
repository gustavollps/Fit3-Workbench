package dev.fit3.home

import java.io.File
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test

/** The same checked-in bytes are parsed and fingerprinted by the band host test. */
class MusicPlaylistsInteropTest {
    @Test fun kotlinEncoderMatchesBandFixture() {
        val root = generateSequence(File(System.getProperty("user.dir")).absoluteFile) { it.parentFile }
            .first { File(it, "watch/tests/musiclists_interop.hex").isFile }
        val hex = File(root, "watch/tests/musiclists_interop.hex").readText().trim()
        val fixture = hex.chunked(2).map { it.toInt(16).toByte() }.toByteArray()
        val prefix = ByteArray(5000) { ((it * 37 + 11) and 255).toByte() }
        val entries = listOf(MusicPlaylists.fingerprint(4, prefix), MusicPlaylists.fingerprint(254, "song".toByteArray()))
        val lists = listOf(MusicPlaylists.ListEntry("Favorites", entries), MusicPlaylists.ListEntry("Other", emptyList()))
        assertArrayEquals(fixture, MusicPlaylists.encode(lists))
        assertEquals(lists, MusicPlaylists.decode(fixture))
    }
}
