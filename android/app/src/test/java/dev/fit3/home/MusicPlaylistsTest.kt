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
    @Test fun resetBandHasNoPlaylistFileAndReadReturnsNullWithoutWriting() {
        val band = MockBand(); val files = BandFiles(band.input, band.output) { }
        assertNull(MusicPlaylists.read(files))
        assertFalse(band.files.containsKey(MusicPlaylists.PATH))
    }
    @Test fun damagedPlaylistFileIsReportedAsUnreadableNotMissing() {
        val band = MockBand(mutableMapOf(MusicPlaylists.PATH to ByteArray(30) { 9 })); val files = BandFiles(band.input, band.output) { }
        val e = assertThrows(MusicPlaylists.Unreadable::class.java) { MusicPlaylists.read(files) }
        assertFalse(e.missing)
    }
    @Test fun readAndSlotInvalidationKeepOtherSongs() {
        val a = MusicPlaylists.fingerprint(1, byteArrayOf(1)); val b = MusicPlaylists.fingerprint(2, byteArrayOf(2))
        val lists = listOf(MusicPlaylists.ListEntry("A", listOf(a, b)))
        val band = MockBand(mutableMapOf(MusicPlaylists.PATH to MusicPlaylists.encode(lists))); val files = BandFiles(band.input, band.output) { }
        assertEquals(lists, MusicPlaylists.read(files))
        assertEquals(listOf(MusicPlaylists.ListEntry("A", listOf(b))), MusicPlaylists.withoutSlot(lists, 1))
        assertEquals(lists, MusicPlaylists.withoutSlot(lists, 5))
    }
    @Test fun missingFileSkipsInvalidationOnlyWhereTheKnownCatalogHasNoMemberOfTheSlot() {
        val a = MusicPlaylists.fingerprint(1, byteArrayOf(1))
        val known = listOf(MusicPlaylists.ListEntry("A", listOf(a)))
        assertFalse(MusicPlaylists.missingFileAllowsSkip(known, 1))   // a failed open could hide a real reference
        assertTrue(MusicPlaylists.missingFileAllowsSkip(known, 2))
        assertTrue(MusicPlaylists.missingFileAllowsSkip(emptyList(), 1))
        assertTrue(MusicPlaylists.missingFileAllowsSkip(null, 1))     // unknown: allowed, but the caller flags it
    }
}
