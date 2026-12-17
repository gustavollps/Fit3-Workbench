package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class MusicDuplicatesTest {
    private val prefixA = ByteArray(4096) { (it * 7).toByte() }
    private val prefixB = ByteArray(4096) { (it * 11).toByte() }
    private fun onBand(slot: Int, prefix: ByteArray, bytes: Long, complete: Boolean = true) =
        MusicBand.Slot(slot, MusicBand.State.TRACK, MusicBand.Track("Flying to the clouds", "Artist", MusicCodec.OPUS_96, 100, 2000, complete), bytes, null,
            MusicPlaylists.fingerprint(slot, prefix))

    @Test fun theSameFingerprintAndSizeIsTheSameSongInAnySlot() {
        val key = MusicDuplicates.key(prefixA, 5000)
        assertTrue(MusicDuplicates.matches(onBand(9, prefixA, 5000), key))
        assertFalse(MusicDuplicates.matches(onBand(9, prefixA, 5001), key))
        assertFalse(MusicDuplicates.matches(onBand(9, prefixB, 5000), key))
        assertTrue(MusicDuplicates.matches(onBand(9, prefixA, 0, complete = false), key))     // the band could not measure the size: the fingerprint decides
        assertFalse(MusicDuplicates.matches(MusicBand.Slot(9, MusicBand.State.TRACK, onBand(9, prefixA, 5000).track, 5000), key))   // no fingerprint: unknown, not a duplicate
        assertFalse(MusicDuplicates.matches(MusicBand.clearedSlot(9), key))
        assertEquals(9, MusicDuplicates.slotOf(listOf(MusicBand.clearedSlot(0), onBand(9, prefixA, 5000)), key))
    }

    @Test fun splitSkipsSongsOnTheBandAndRepeatsInTheQueue() {
        data class Song(val name: String, val prefix: ByteArray, val bytes: Long)
        val a = Song("a", prefixA, 5000); val a2 = Song("a again", prefixA, 5000); val b = Song("b", prefixB, 6000); val b2 = Song("b again", prefixB, 6000)
        val band = listOf(onBand(2, prefixA, 5000))
        val split = MusicDuplicates.split(listOf(a, b, a2, b2), { MusicDuplicates.key(it.prefix, it.bytes) }, band)
        assertEquals(listOf(b), split.send)
        assertEquals(listOf(a to 2, a2 to 2), split.onBand)
        assertEquals(listOf(b2), split.repeated)
        val none = MusicDuplicates.split(listOf(a, b), { MusicDuplicates.key(it.prefix, it.bytes) }, emptyList())
        assertEquals(listOf(a, b), none.send); assertTrue(none.onBand.isEmpty()); assertTrue(none.repeated.isEmpty())
    }
}
