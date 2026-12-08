package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class MusicBandCacheTest {
    private val slots = listOf(
        MusicBand.Slot(0, MusicBand.State.TRACK, MusicBand.Track("Hello", "Adele", MusicCodec.OPUS_96, 9000, 180_000, true), 900_080),
        MusicBand.Slot(1, MusicBand.State.EMPTY, fileBytes = 8),
        MusicBand.Slot(2, MusicBand.State.UNPLAYABLE, fileBytes = 80, why = "bad header"))

    @Test fun roundTripKeepsEverySlotAndTheTime() {
        val back = MusicBandCache.decode(MusicBandCache.encode(MusicBandCache.Snapshot(slots, 1234L, stale = true)))!!
        assertEquals(1234L, back.at); assertTrue(back.stale); assertEquals(3, back.slots.size)
        val t = back.slots[0].track!!
        assertEquals("Hello", t.title); assertEquals("Adele", t.artist); assertEquals(MusicCodec.OPUS_96, t.codec)
        assertEquals(180_000L, t.durationMs); assertTrue(t.complete); assertEquals(900_080L, back.slots[0].fileBytes)
        assertEquals(MusicBand.State.EMPTY, back.slots[1].state); assertEquals("bad header", back.slots[2].why)
    }
    @Test fun anEmptyListIsKnownNotMissing() {
        assertEquals(0, MusicBandCache.decode(MusicBandCache.encode(MusicBandCache.Snapshot(emptyList(), 5L)))!!.slots.size)
    }
    @Test fun missingOrCorruptTextMeansUnknown() {
        assertNull(MusicBandCache.decode(null)); assertNull(MusicBandCache.decode("{")); assertNull(MusicBandCache.decode("{\"at\":0,\"slots\":[]}"))
        assertNull(MusicBandCache.decode("{\"at\":1,\"slots\":[{\"slot\":0,\"state\":\"TRACK\",\"bytes\":1}]}"))
    }

    @Test fun fingerprintsSurviveTheRoundTripAndAnOlderListingDecodesWithoutThem() {
        val fp = MusicPlaylists.Entry(0, -123456789, 987654321)
        val withFp = listOf(
            MusicBand.Slot(0, MusicBand.State.TRACK, MusicBand.Track("Hello", "Adele", MusicCodec.OPUS_96, 9000, 180_000, true), 900_080, fingerprint = fp),
            MusicBand.Slot(1, MusicBand.State.TRACK, MusicBand.Track("Other", "X", MusicCodec.SBC, 10, 100, true), 1000))
        val back = MusicBandCache.decode(MusicBandCache.encode(MusicBandCache.Snapshot(withFp, 9L)))!!
        assertEquals(fp, back.slots[0].fingerprint)
        assertNull(back.slots[1].fingerprint)                      // not read: stays unknown, not a zero hash
        val old = org.json.JSONObject(MusicBandCache.encode(MusicBandCache.Snapshot(withFp, 9L)))
        old.getJSONArray("slots").getJSONObject(0).remove("fp1")   // an entry saved before the hashes existed, or a half pair
        assertNull(MusicBandCache.decode(old.toString())!!.slots[0].fingerprint)
        // only a TRACK keeps one, even if the text carries it
        val bogus = org.json.JSONObject(MusicBandCache.encode(MusicBandCache.Snapshot(slots, 9L)))
        bogus.getJSONArray("slots").getJSONObject(1).put("fp1", 1).put("fp2", 2)
        assertNull(MusicBandCache.decode(bogus.toString())!!.slots[1].fingerprint)
    }
}
