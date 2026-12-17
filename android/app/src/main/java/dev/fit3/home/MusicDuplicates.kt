package dev.fit3.home

/**
 * Which songs of a send queue the band already holds, judged from a fresh band index ([MusicIndex.toSlots]): the same playlist fingerprint
 * (the two hashes of the first 4,096 bytes, which include the 80-byte header with title, artist and length) and the same file size. When the band
 * could not measure a slot's size (size 0, track not complete) the fingerprint alone decides. The same song twice in one queue is sent once.
 * Pure; the caller reads the phone files.
 */
object MusicDuplicates {
    /** A song's identity on the band, independent of its slot. */
    data class Key(val bytes: Long, val hash1: Int, val hash2: Int)

    /** [prefix]: the first bytes of the song file (at most [MusicBand.FINGERPRINT_BYTES]), [bytes]: its whole size. */
    fun key(prefix: ByteArray, bytes: Long): Key = MusicPlaylists.fingerprint(0, prefix).let { Key(bytes, it.hash1, it.hash2) }

    /** True when [slot] holds the song with [key]. */
    fun matches(slot: MusicBand.Slot, key: Key): Boolean {
        val track = slot.track ?: return false
        val fp = slot.fingerprint ?: return false
        if (slot.state != MusicBand.State.TRACK || fp.hash1 != key.hash1 || fp.hash2 != key.hash2) return false
        return slot.fileBytes == key.bytes || (slot.fileBytes == 0L && !track.complete)
    }

    /** The first slot in [band] that holds [key], or null. */
    fun slotOf(band: List<MusicBand.Slot>, key: Key): Int? = band.firstOrNull { matches(it, key) }?.slot

    /** [send]: what to send, in queue order. [onBand]: songs the band holds already, with the slot. [repeated]: later copies of a song earlier in the queue. */
    data class Split<T>(val send: List<T>, val onBand: List<Pair<T, Int>>, val repeated: List<T>)

    fun <T> split(queue: List<T>, key: (T) -> Key, band: List<MusicBand.Slot>): Split<T> {
        val send = ArrayList<T>(); val onBand = ArrayList<Pair<T, Int>>(); val repeated = ArrayList<T>()
        val seen = HashSet<Key>()
        for (item in queue) {
            val k = key(item)
            val slot = slotOf(band, k)
            when {
                slot != null -> onBand += item to slot
                !seen.add(k) -> repeated += item
                else -> send += item
            }
        }
        return Split(send, onBand, repeated)
    }
}
