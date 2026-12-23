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
    // A confirmed listing: trusted with no time limit; only a stale mark, a desync flag or no list at all asks for a new band read.
    @Test fun confirmedMeansPresentNotStaleNotFlaggedWithNoTimeLimit() {
        val old = MusicBandCache.Snapshot(slots, 1L)                       // read long ago: still confirmed
        assertTrue(MusicBandCache.confirmed(old, desynced = false))
        assertFalse(MusicBandCache.confirmed(null, desynced = false))
        assertFalse(MusicBandCache.confirmed(old.copy(stale = true), desynced = false))
        assertFalse(MusicBandCache.confirmed(old, desynced = true))
    }

    @Test fun openingOnTheBandReadsTheBandOnlyWhenTheListIsInDoubtAndOnlyOnce() {
        val ok = MusicBandCache.Snapshot(slots, 1L)
        assertFalse(MusicBandCache.refreshOnOpen(ok, desynced = false, triedSinceRead = false))       // confirmed: shown as is, no timer
        assertTrue(MusicBandCache.refreshOnOpen(null, desynced = false, triedSinceRead = false))
        assertTrue(MusicBandCache.refreshOnOpen(ok.copy(stale = true), desynced = false, triedSinceRead = false))
        assertTrue(MusicBandCache.refreshOnOpen(ok, desynced = true, triedSinceRead = false))
        assertFalse(MusicBandCache.refreshOnOpen(null, desynced = false, triedSinceRead = true))       // a band that did not answer is not polled on every switch
    }

    // The library's marks: full only from a confirmed listing, dimmed (not hidden) from one in doubt.
    @Test fun aListingInDoubtDimsTheMarksInsteadOfHidingThem() {
        val (prefix, total) = song("A", 900); val key = MusicDuplicates.key(prefix, total)
        val s = MusicBandCache.Snapshot(listOf(MusicBand.sentSlot(0, prefix, total)), 1L)
        assertEquals(MusicBandCache.Mark.ON_BAND, MusicBandCache.mark(s, false, key))
        assertEquals(MusicBandCache.Mark.LAST_KNOWN, MusicBandCache.mark(s.copy(stale = true), false, key))
        assertEquals(MusicBandCache.Mark.LAST_KNOWN, MusicBandCache.mark(s, true, key))
        assertEquals(MusicBandCache.Mark.NONE, MusicBandCache.mark(s, false, key.copy(bytes = total + 1)))
        assertEquals(MusicBandCache.Mark.NONE, MusicBandCache.mark(null, false, key))
    }

    @Test fun anEmptyReadDuringAPendingMigrationKeepsTheKnownSongsInDoubt() {
        val prev = MusicBandCache.Snapshot(slots, 1L)
        val kept = MusicBandCache.adopt(prev, emptyList(), 9L, migrationPending = true)
        assertEquals(prev.copy(stale = true), kept); assertFalse(MusicBandCache.confirmed(kept, false))   // no command plans from it
        assertEquals(MusicBandCache.Snapshot(emptyList(), 9L), MusicBandCache.adopt(prev, emptyList(), 9L, migrationPending = false))
        assertEquals(MusicBandCache.Snapshot(slots, 9L), MusicBandCache.adopt(prev.copy(stale = true), slots, 9L, migrationPending = true))
        assertEquals(MusicBandCache.Snapshot(emptyList(), 9L), MusicBandCache.adopt(null, emptyList(), 9L, migrationPending = true))
    }

    @Test fun showingMusicAsksForACheckOnlyOfAStaleUnflaggedListWithNoMigrationPending() {
        val stale = MusicBandCache.Snapshot(slots, 1L, stale = true)
        assertTrue(MusicBandCache.checkOnShown(stale, false, false))
        assertFalse(MusicBandCache.checkOnShown(stale.copy(stale = false), false, false))
        assertFalse(MusicBandCache.checkOnShown(stale, true, false)); assertFalse(MusicBandCache.checkOnShown(stale, false, true))
        assertFalse(MusicBandCache.checkOnShown(null, false, false))
    }

    @Test fun aMismatchInTheSessionRetriesOnceOnlyFromACachedListWithNothingUnverified() {
        val changed = MusicBand.ListingChanged("Slot 3 now holds a song")
        assertTrue(MusicBandCache.retryAfter(changed, listingWasFresh = false, unverifiedWrites = 0))
        assertFalse(MusicBandCache.retryAfter(changed, listingWasFresh = true, unverifiedWrites = 0))  // the retry itself, or a scan read for this command
        assertFalse(MusicBandCache.retryAfter(changed, listingWasFresh = false, unverifiedWrites = 1)) // a written song still waits for its check
        assertFalse(MusicBandCache.retryAfter(BandFiles.BandException("link lost"), listingWasFresh = false, unverifiedWrites = 0))
        assertFalse(MusicBandCache.retryAfter(MusicMessages.UserError(MusicMessages.NO_SPACE), listingWasFresh = false, unverifiedWrites = 0))
    }

    /** A v1 SBC song file's first bytes (at most the fingerprint span) and its whole size. */
    private fun song(title: String, frames: Int): Pair<ByteArray, Long> {
        val total = 80L + frames * 83L
        val p = ByteArray(minOf(MusicBand.FINGERPRINT_BYTES.toLong(), total).toInt())
        "F3SB".toByteArray().copyInto(p); p[4] = 1; p[5] = 0xBD.toByte(); p[6] = 35
        p[8] = (frames and 255).toByte(); p[9] = (frames shr 8).toByte(); p[12] = 83
        title.toByteArray().copyInto(p, 16); "Artist".toByteArray().copyInto(p, 48)
        for (i in 80 until p.size) p[i] = (i * 7 + title.length).toByte()
        return p to total
    }

    @Test fun planningFromTheCacheTakesMarkersThenSlotsWithoutAFile() {
        val list = listOf(slots[0], MusicBand.Slot(1, MusicBand.State.EMPTY), MusicBand.clearedSlot(2), slots[2].let { MusicBand.Slot(3, it.state, fileBytes = 80, why = "x") })
        val two = MusicBandCache.plan(list, 2)!!
        assertEquals(listOf(2, 1), two.slots); assertEquals(setOf(2), two.exact)
        assertEquals(listOf(2, 1, 4, 5), MusicBandCache.plan(list, 4)!!.slots)      // past the last listed slot: no file
        assertEquals(MusicTransfer.SLOTS - 2, MusicBandCache.plan(list, MusicTransfer.SLOTS - 2)!!.slots.size)
        assertNull(MusicBandCache.plan(list, MusicTransfer.SLOTS - 1))               // the song and the unplayable slot are never used
    }

    @Test fun verifiedSendsAndRemovalsPatchTheCacheSoTheNextCommandNeedsNoBandRead() {
        var list = listOf(slots[0], MusicBand.clearedSlot(1))
        val (prefixA, totalA) = song("Song A", 100); val (prefixB, totalB) = song("Song B", 120)
        val plan = MusicBandCache.plan(list, 2)!!
        assertEquals(listOf(1, 2), plan.slots)
        list = MusicBand.withSlotAt(list, MusicBand.sentSlot(1, prefixA, totalA))
        list = MusicBand.withSlotAt(list, MusicBand.sentSlot(2, prefixB, totalB))
        list = MusicBand.withSlotAt(list, MusicBand.clearedSlot(0))                  // a verified removal
        val back = MusicBandCache.decode(MusicBandCache.encode(MusicBandCache.Snapshot(list, 7L)))!!
        assertTrue(MusicBandCache.confirmed(back, desynced = false))
        // the sent songs are known with their fingerprint and size: the duplicate check finds them without reading the band
        assertEquals(1, MusicDuplicates.slotOf(back.slots, MusicDuplicates.key(prefixA, totalA)))
        assertEquals(2, MusicDuplicates.slotOf(back.slots, MusicDuplicates.key(prefixB, totalB)))
        // the next queue goes to the removed song's marker first, then past the last listed slot
        val next = MusicBandCache.plan(back.slots, 2)!!
        assertEquals(listOf(0, 3), next.slots); assertEquals(setOf(0), next.exact)
    }
}
