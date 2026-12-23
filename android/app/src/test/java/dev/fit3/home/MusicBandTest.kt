package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class MusicBandTest {
    private fun header(version: Int, frames: Int, title: String = "Song", artist: String = "Band"): ByteArray {
        val b = ByteArray(80)
        "F3SB".toByteArray().copyInto(b); b[4] = version.toByte(); b[6] = 35
        for (i in 0..3) b[8 + i] = (frames ushr (8 * i)).toByte()
        if (version == 1) { b[5] = 0xBD.toByte(); b[12] = 83 } else { b[5] = 0xFD.toByte(); b[7] = 1; b[12] = 240.toByte() }
        title.toByteArray().copyInto(b, 16); artist.toByteArray().copyInto(b, 48)
        return b
    }
    private fun client(band: MockBand) = BandFiles(band.input, band.output) { }

    @Test fun tombstoneIsShorterThanAHeaderAndNeverParsesAsTrack() {
        assertEquals(8, MusicBand.TOMBSTONE.size)
        assertTrue(MusicBand.TOMBSTONE.size < MusicTransfer.HEADER_BYTES)
        assertEquals(MusicBand.State.EMPTY, MusicBand.parse(3, MusicBand.TOMBSTONE, 8).state)
        assertTrue(MusicBand.isTombstone(MusicBand.TOMBSTONE)); assertFalse(MusicBand.isTombstone(ByteArray(8)))
    }
    @Test fun headerDurationAndBandCodecLabel() {
        assertEquals(180_000L, MusicBand.durationOfHeader(header(2, 9000)))
        assertEquals(9_999L, MusicBand.durationOfHeader(header(1, 3445)))
        assertEquals(0L, MusicBand.durationOfHeader(ByteArray(4)))
        val known = MusicBand.parse(0, header(2, 9000), 80 + 9000L * 240)
        assertEquals(MusicCodec.opusByRate(9000, 80 + 9000L * 240).label, MusicBand.codecLabel(known))
        val guess = MusicBand.Slot(1, MusicBand.State.TRACK, MusicBand.Track("t", "a", MusicCodec.OPUS_96, 10, 200, false), 0)
        assertEquals("", MusicBand.codecLabel(guess))
        assertEquals("", MusicBand.codecLabel(MusicBand.Slot(2, MusicBand.State.EMPTY)))
    }
    @Test fun opusDurationIs20msPerPacketAndNamesAreRead() {
        val s = MusicBand.parse(0, header(2, 9000, "Hello", "Adele"), 80 + 9000L * 240)
        assertEquals(MusicBand.State.TRACK, s.state)
        assertEquals(MusicCodec.OPUS_96, s.track!!.codec); assertEquals(180_000L, s.track!!.durationMs)
        assertEquals("Hello", s.track!!.title); assertEquals("Adele", s.track!!.artist)
        assertEquals("3:00", MusicBand.clock(s.track!!.durationMs)); assertTrue(s.track!!.complete)
        assertEquals(MusicCodec.OPUS_64, MusicBand.parse(0, header(2, 9000, "Hello", "Adele"), 80 + 9000L * 160).track!!.codec)
    }
    @Test fun sbcDurationUsesFramesTimesSamplesOverRate() {
        // 0xBD: 44.1 kHz, 16 blocks, 8 subbands = 128 samples per frame, as sbf_duration_ms
        assertEquals(9_999L, MusicBand.durationMs(MusicCodec.SBC, 3445, 0xBD))
        val s = MusicBand.parse(1, header(1, 3445), 80 + 3445L * 83)
        assertEquals(MusicCodec.SBC, s.track!!.codec); assertEquals(9_999L, s.track!!.durationMs)
    }
    @Test fun sbcFrameLengthMatchesTheKnownTrackFormat() = assertEquals(83, MusicBand.sbcFrameLen(0xBD, 35))
    @Test fun shortFileMissingFileAndBadHeadersAreNotTracks() {
        assertEquals(MusicBand.State.EMPTY, MusicBand.parse(0, null, null).state)
        assertEquals(MusicBand.State.UNPLAYABLE, MusicBand.parse(0, ByteArray(79), 79).state)
        assertEquals(MusicBand.State.UNPLAYABLE, MusicBand.parse(0, ByteArray(0), 0).state)
        assertEquals(MusicBand.State.UNPLAYABLE, MusicBand.parse(0, ByteArray(8), 8).state)
        assertEquals(MusicBand.State.UNPLAYABLE, MusicBand.parse(0, ByteArray(80), 80).state)
        val v3 = header(2, 10).also { it[4] = 3 }
        assertEquals(MusicBand.State.UNPLAYABLE, MusicBand.parse(0, v3, 4000).state)
        val badLen = header(1, 10).also { it[12] = 82 }
        assertEquals(MusicBand.State.UNPLAYABLE, MusicBand.parse(0, badLen, 4000).state)
        val noFrames = header(2, 0)
        assertEquals(MusicBand.State.UNPLAYABLE, MusicBand.parse(0, noFrames, 4000).state)
    }
    @Test fun truncatedPayloadStillListsButIsMarkedIncomplete() {
        val s = MusicBand.parse(0, header(1, 100), 80 + 83 * 10L)
        assertEquals(MusicBand.State.TRACK, s.state); assertFalse(s.track!!.complete)
    }
    @Test fun readsOnlyTheFirstBlockOfALargeFile() {
        val big = header(2, 1000) + ByteArray(50_000)
        val band = MockBand(mutableMapOf("/user/appdata/music/t004.f3sb" to big))
        val slot = MusicBand.readSlot(client(band), 4)
        assertEquals(MusicBand.State.TRACK, slot.state); assertEquals(big.size.toLong(), slot.fileBytes)
        assertEquals(1, band.log.count { it == "062" })         // MockBand serves 1000-byte blocks: one block, not fifty
    }
    @Test fun slotPathsHaveThreeDigitsAndNoFixedTwelve() {
        assertEquals("/user/appdata/music/t000.f3sb", MusicTransfer.path(0)); assertEquals("/user/appdata/music/t011.f3sb", MusicTransfer.path(11))
        assertEquals("/user/appdata/music/t254.f3sb", MusicTransfer.path(MusicTransfer.SLOTS - 1))
        assertEquals(255, MusicTransfer.SLOTS)
        assertThrows(IllegalArgumentException::class.java) { MusicTransfer.path(MusicTransfer.SLOTS) }
        assertThrows(IllegalArgumentException::class.java) { MusicTransfer.path(-1) }
    }
    /** Every Music file lives in the app data folder that the band's Music app creates (watch/appdata.h), with the names the band headers build, and stays within
     * the Storage manager's 59-character path limit (watch/stmfile.h STM_PATH_MAX). */
    @Test fun musicFilesLiveInTheAppDataFolderAndMatchTheBandHeaders() {
        assertEquals("/user/appdata/music", MusicTransfer.DIR)
        val paths = listOf(MusicTransfer.path(0), MusicTransfer.path(MusicTransfer.SLOTS - 1), MusicTransfer.REFRESH_PATH, MusicIndex.PATH, MusicPlaylists.PATH,
            MusicHashVerify.REQUEST_PATH, MusicHashVerify.RESULT_PATH)
        for (p in paths) { assertTrue(p, p.startsWith(MusicTransfer.DIR + "/")); assertTrue(p, p.length <= 59) }
        assertEquals(MusicTransfer.REFRESH_PATH, MusicHashVerify.REQUEST_PATH)
        val watch = listOf(java.io.File("../../watch"), java.io.File("../watch")).first { java.io.File(it, "appdata.h").isFile }
        fun h(name: String) = java.io.File(watch, name).readText()
        assertTrue(h("appdata.h").contains("#define APPDATA_DIR \"${BandFiles.APPDATA_DIR}\""))
        assertTrue(h("musicdir.h").contains("#define MUSIC_DIR APPDATA_DIR \"/${MusicTransfer.DIR.substringAfterLast('/')}\""))
        assertFalse(Regex("#define\\s+\\w+\\s+APPDATA_DIR\\s+\"/").containsMatchIn(h("appdata.h")))   // appdata.h stays generic: each app names its folder in its own header
        assertTrue(h("musicindex.h").contains("MUSIC_DIR \"/${MusicIndex.PATH.substringAfterLast('/')}\""))
        assertTrue(h("musiclists.h").contains("MUSIC_DIR \"/${MusicPlaylists.PATH.substringAfterLast('/')}\""))
        assertTrue(h("musicrefresh.h").contains("MUSIC_DIR \"/${MusicTransfer.REFRESH_PATH.substringAfterLast('/')}\""))
        assertTrue(h("musichash.h").contains("MUSIC_DIR \"/${MusicHashVerify.RESULT_PATH.substringAfterLast('/')}\""))
        assertTrue(h("musicpage.h").contains("MUSIC_DIR \"/t\""))
        assertTrue(h("musiclog.h").contains("#define MLG_PATH MUSIC_DIR \"/log.txt\""))
    }
    @Test fun listStopsAfterFourMissingFilesAndDropsTheTrailingOnes() {
        val band = MockBand(mutableMapOf("/user/appdata/music/t001.f3sb" to header(2, 10), "/user/appdata/music/t002.f3sb" to MusicBand.TOMBSTONE.copyOf()))
        val all = MusicBand.list(client(band), pause = { })
        assertEquals(3, all.size)                                   // 000 missing (kept, it is inside the list), 001 track, 002 marker; 003..006 missing end the scan
        assertEquals(MusicBand.State.TRACK, all[1].state)
        assertEquals(MusicBand.State.EMPTY, all[2].state); assertEquals(8L, all[2].fileBytes)
        assertEquals(7, band.log.count { it.startsWith("061/user/appdata/music/t") })   // 000..006
        assertEquals(0, MusicBand.list(client(MockBand()), pause = { }).size)
    }
    @Test fun listStartsANewSessionAfterEveryHeaderItReadsOfALongFile() {
        val long = header(2, 10, "A").copyOf(5000)
        val band = MockBand(mutableMapOf("/user/appdata/music/t000.f3sb" to long, "/user/appdata/music/t001.f3sb" to long, "/user/appdata/music/t002.f3sb" to MusicBand.TOMBSTONE.copyOf()))
        var sessions = 0
        val all = MusicBand.list({ work -> sessions++; work(client(band)) }, pause = { })
        assertEquals(3, all.size)
        assertEquals(3, sessions)      // 000 | 001 | 002 and the missing ones: a header of a long file ends its session
    }
    @Test fun listCoversMoreThanTwelveSongs() {
        val files = (0 until 30).associate { MusicTransfer.path(it) to header(2, 10, "S$it") }.toMutableMap()
        val all = MusicBand.list(client(MockBand(files)), pause = { })
        assertEquals(30, all.size); assertTrue(all.all { it.state == MusicBand.State.TRACK })
        assertEquals("S29", all[29].track!!.title); assertEquals("Slot 30: S29", all[29].label())
    }
    @Test fun aGapOfThreeIsToleratedAndFirstFreeTakesClearedSlotsFirst() {
        val band = MockBand(mutableMapOf("/user/appdata/music/t000.f3sb" to header(2, 10), "/user/appdata/music/t004.f3sb" to header(2, 10), "/user/appdata/music/t005.f3sb" to MusicBand.TOMBSTONE.copyOf()))
        val all = MusicBand.list(client(band), pause = { })
        assertEquals(6, all.size)
        assertEquals(1, MusicBand.firstFree(all))                   // the lowest empty slot, a never-written one inside the list
        val full = all.map { if (it.state == MusicBand.State.EMPTY) MusicBand.Slot(it.slot, MusicBand.State.TRACK, MusicBand.Track("t", "a", MusicCodec.SBC, 1, 1, true)) else it }
        assertEquals(6, MusicBand.firstFree(full))                  // no free slot inside: the next number
        assertEquals(0, MusicBand.firstFree(emptyList()))
        val everything = (0 until MusicTransfer.SLOTS).map { MusicBand.Slot(it, MusicBand.State.UNPLAYABLE) }
        assertNull(MusicBand.firstFree(everything))                 // all 255 names in use
    }
    @Test fun clearWritesTombstoneVerifiesAndReturnsPreviousContent() {
        val band = MockBand(mutableMapOf("/user/appdata/music/t007.f3sb" to header(2, 10, "Old") + ByteArray(5000)))
        val before = MusicBand.clear(client(band), 7)
        assertEquals("Old", before.track!!.title)
        assertArrayEquals(MusicBand.TOMBSTONE, band.files["/user/appdata/music/t007.f3sb"])
        assertEquals(MusicBand.State.EMPTY, MusicBand.readSlot(client(band), 7).state)
        assertTrue(MusicBand.clearedMessage(before).contains("Slot 8"))
    }
    @Test fun clearFailsWhenTheBandStillReportsALongerFile() {
        // a band that keeps the old tail after a shorter write: read-back is longer than the marker
        val band = MockBand(mutableMapOf("/user/appdata/music/t002.f3sb" to header(2, 10)), keepTailOnShortWrite = true)
        assertThrows(BandFiles.BandException::class.java) { MusicBand.clear(client(band), 2) }
    }
    @Test fun clearOfAnEmptySlotStillWritesTheMarker() {
        val band = MockBand()
        MusicBand.clear(client(band), 0)
        assertArrayEquals(MusicBand.TOMBSTONE, band.files["/user/appdata/music/t000.f3sb"])
    }

    @Test fun listPausesAfterAPresentFileButNotAfterAMissingOneAndUsesTheLongPauseForALongFile() {
        val band = MockBand(mutableMapOf("/user/appdata/music/t000.f3sb" to header(2, 10), "/user/appdata/music/t001.f3sb" to MusicBand.TOMBSTONE.copyOf()))
        val pauses = ArrayList<Long>()
        MusicBand.list(client(band), pause = { pauses += it })
        assertEquals(listOf(250L, 250L), pauses)                    // slots 000 and 001 exist; the four missing ones that end the scan add none
        val long = MockBand(mutableMapOf("/user/appdata/music/t000.f3sb" to header(2, 10).copyOf(5000)))
        pauses.clear()
        MusicBand.list({ work -> work(client(long)) }, pause = { pauses += it })
        assertEquals(listOf(2300L), pauses)                         // the open export of a long file: the new session waits, no extra 250
    }
    @Test fun aSmallFileGetsItsPlaylistFingerprintFromTheHeaderReadAndALargeOneDoesNot() {
        val small = header(2, 10, "Tiny").copyOf(500)               // whole file inside the first 1,000-byte block
        val band = MockBand(mutableMapOf("/user/appdata/music/t003.f3sb" to small, "/user/appdata/music/t004.f3sb" to header(2, 10) + ByteArray(50_000)))
        val s = MusicBand.readSlot(client(band), 3)
        assertEquals(MusicPlaylists.fingerprint(3, small), s.fingerprint)
        assertNull(MusicBand.readSlot(client(band), 4).fingerprint)  // the band answered in smaller blocks than 4,096: no extra reads, no fingerprint
        assertNull(MusicBand.readSlot(client(MockBand(mutableMapOf("/user/appdata/music/t000.f3sb" to MusicBand.TOMBSTONE.copyOf()))), 0).fingerprint)
    }
    @Test fun sentSlotFingerprintsTheFirst4096BytesOnlyWhenEnoughOfThemAreKnown() {
        val prefix = header(2, 50) + ByteArray(4016) { (it * 3).toByte() }
        assertEquals(4096, prefix.size)
        val full = MusicBand.sentSlot(5, prefix, 90_000)
        assertEquals(MusicBand.State.TRACK, full.state); assertEquals(90_000L, full.fileBytes)
        assertEquals(MusicPlaylists.fingerprint(5, prefix), full.fingerprint)
        assertNull(MusicBand.sentSlot(5, prefix.copyOf(1000), 90_000).fingerprint)         // fewer than 4,096 of a longer file
        val whole = header(2, 10).copyOf(300)
        assertEquals(MusicPlaylists.fingerprint(5, whole), MusicBand.sentSlot(5, whole, 300).fingerprint)  // a short file is fingerprinted whole
    }
    @Test fun clearedSlotMatchesWhatTheBandListingReturnsForTheMarker() {
        val parsed = MusicBand.parse(3, MusicBand.TOMBSTONE, MusicBand.TOMBSTONE.size.toLong())
        val patched = MusicBand.clearedSlot(3)
        assertEquals(parsed.state, patched.state); assertEquals(parsed.fileBytes, patched.fileBytes)
        assertEquals(parsed.slot, patched.slot); assertNull(patched.track)
    }

    @Test fun withSlotReplacesOrAppendsAndRefusesAGap() {
        fun t(n: Int) = MusicBand.Slot(n, MusicBand.State.TRACK, MusicBand.Track("t$n", "a", MusicCodec.SBC, 1, 1, true))
        val listed = listOf(t(0), MusicBand.Slot(1, MusicBand.State.EMPTY, fileBytes = 8))
        val replaced = MusicBand.withSlot(listed, t(1))
        assertEquals("t1", replaced[1].track!!.title); assertEquals(2, replaced.size)
        assertEquals(MusicBand.State.EMPTY, listed[1].state)       // the input list is untouched
        assertEquals(3, MusicBand.withSlot(listed, t(2)).size)
        assertThrows(IllegalArgumentException::class.java) { MusicBand.withSlot(listed, t(3)) }
    }
    @Test fun clearCheckSeesTheSlotAsItIsAndAMismatchAbortsBeforeAnyWrite() {
        val band = MockBand(mutableMapOf("/user/appdata/music/t007.f3sb" to header(2, 10, "Other song") + ByteArray(5000)))
        var seen: String? = null
        val e = assertThrows(IllegalStateException::class.java) {
            MusicBand.clear(client(band), 7) { seen = it.track?.title; check(it.track?.title == "Old song") { "slot 8 changed" } }
        }
        assertEquals("slot 8 changed", e.message); assertEquals("Other song", seen)
        assertEquals(80 + 5000, band.files["/user/appdata/music/t007.f3sb"]!!.size)          // untouched
        assertTrue(band.log.none { it == "300" || it.startsWith("33bin") })       // no write was even started: the marker is never written
    }
    @Test fun clearCheckThatAcceptsLetsTheMarkerBeWritten() {
        val band = MockBand(mutableMapOf("/user/appdata/music/t007.f3sb" to header(2, 10, "Old song") + ByteArray(5000)))
        var calls = 0
        val before = MusicBand.clear(client(band), 7) { calls++; check(it.track?.title == "Old song") }
        assertEquals(1, calls); assertEquals("Old song", before.track!!.title)
        assertArrayEquals(MusicBand.TOMBSTONE, band.files["/user/appdata/music/t007.f3sb"])
    }

    private fun track(slot: Int, title: String = "Song", bytes: Long = 8380, complete: Boolean = true, codec: MusicCodec = MusicCodec.OPUS_128, fp: MusicPlaylists.Entry? = null) =
        MusicBand.Slot(slot, MusicBand.State.TRACK, MusicBand.Track(title, "Band", codec, 100, 2000, complete), bytes, null, fp)

    @Test fun withSlotAtFillsAGapWithSlotsThatHaveNoFile() {
        val out = MusicBand.withSlotAt(listOf(track(0)), track(3, "New"))
        assertEquals(listOf(0, 1, 2, 3), out.map { it.slot })
        assertEquals(MusicBand.State.EMPTY, out[1].state); assertEquals(0L, out[2].fileBytes)
        assertEquals("New", out[3].track!!.title)
        assertEquals("Swap", MusicBand.withSlotAt(out, track(1, "Swap"))[1].track!!.title)
    }

    @Test fun stillListedComparesTheSizeOnlyWhenTheListingKnewIt() {
        val fp = MusicPlaylists.Entry(4, 1, 2)
        val live = track(4, bytes = 9000, codec = MusicCodec.OPUS_128, fp = fp)
        // A fresh index without sizes: size 0, not complete, Opus reported as 96.
        assertTrue(MusicBand.stillListed(track(4, bytes = 0, complete = false, codec = MusicCodec.OPUS_96, fp = fp), live))
        assertFalse(MusicBand.stillListed(track(4, bytes = 0, complete = false, codec = MusicCodec.SBC, fp = fp), live))
        assertTrue(MusicBand.stillListed(track(4, bytes = 9000, fp = fp), live))
        assertFalse(MusicBand.stillListed(track(4, bytes = 9001, fp = fp), live))
        assertFalse(MusicBand.stillListed(track(4, bytes = 9000, fp = MusicPlaylists.Entry(4, 1, 3)), live))
        assertTrue(MusicBand.stillListed(track(4, bytes = 9000), live))                       // no fingerprint in the listing: the rest decides
        assertFalse(MusicBand.stillListed(track(4, "Other", bytes = 9000, fp = fp), live))
        assertFalse(MusicBand.stillListed(null, live))
        assertFalse(MusicBand.stillListed(track(4, bytes = 9000, fp = fp), MusicBand.clearedSlot(4)))
    }
}
