package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class MusicTransferTest {
    private fun track(): ByteArray {
        val b = ByteArray(80 + 83 * 2)
        "F3SB".toByteArray().copyInto(b); b[4] = 1; b[5] = 0xbd.toByte(); b[6] = 35
        b[8] = 2; b[12] = 83
        for (i in 0..1) { val p = 80 + i * 83; b[p] = 0x9c.toByte(); b[p + 1] = 0xbd.toByte(); b[p + 2] = 35 }
        return b
    }
    private fun client(band: MockBand) = BandFiles(band.input, band.output) { }
    private fun probe(part: Int, user: Long, nand: Long) = "SP1 $part\nuser $user 100000000\nnand $nand 100000000\n".toByteArray()
    private fun send(band: MockBand) = MusicTransfer.sendFiles(client(band), track(), 2, "ab:cd:ef:12:34:56")

    @Test fun selectionWritesAndVerifiesAddressWithoutSendingSong() {
        val band = MockBand()
        MusicTransfer.saveAddressFiles(client(band), "ab:cd:ef:12:34:56")
        assertArrayEquals("AB:CD:EF:12:34:56".toByteArray(), band.files[MusicTransfer.ADDRESS_PATH])
        assertEquals(setOf(MusicTransfer.ADDRESS_PATH), band.files.keys)
        assertEquals(2, band.log.count { it.startsWith("061${MusicTransfer.ADDRESS_PATH}") })
        val writes = band.log.count { it.startsWith("33bin,") }
        MusicTransfer.saveAddressFiles(client(band), "AB:CD:EF:12:34:56")
        assertEquals(writes, band.log.count { it.startsWith("33bin,") })
    }

    @Test fun selectionReportsFailedWriteOrReadbackAndDoesNotWriteAfterReadError() {
        val refused = MockBand(refuseWrites = true)
        assertThrows(BandFiles.BandException::class.java) { MusicTransfer.saveAddressFiles(client(refused), "ab:cd:ef:12:34:56") }
        val badRead = MockBand(readReplyOverride = "ERROR")
        assertThrows(BandFiles.BandException::class.java) { MusicTransfer.saveAddressFiles(client(badRead), "ab:cd:ef:12:34:56") }
        assertTrue(badRead.log.none { it == "300" })
        val tail = MockBand(mutableMapOf(MusicTransfer.ADDRESS_PATH to "r:00:00:00:00:00:00".toByteArray()), keepTailOnShortWrite = true)
        assertThrows(BandFiles.BandException::class.java) { MusicTransfer.saveAddressFiles(client(tail), "ab:cd:ef:12:34:56") }
    }

    @Test fun queueProgressAccountsForDifferentSongSizes() {
        assertEquals(0, MusicTransfer.queuePercent(0, 100, 400, 0))
        assertEquals(12, MusicTransfer.queuePercent(0, 100, 400, 50))
        assertEquals(25, MusicTransfer.queuePercent(0, 100, 400, 100))
        assertEquals(25, MusicTransfer.queuePercent(100, 300, 400, 0))
        assertEquals(62, MusicTransfer.queuePercent(100, 300, 400, 50))
        assertEquals(100, MusicTransfer.queuePercent(100, 300, 400, 100))
    }

    @Test fun sendsFixedPathsAndVerifiesBoth() {
        val band = MockBand(mutableMapOf(BandSpace.PATH to probe(1, 20_000_000, 1)))
        send(band)
        assertArrayEquals(track(), band.files["/user/music002.f3sb"])
        assertArrayEquals("AB:CD:EF:12:34:56".toByteArray(), band.files[MusicTransfer.ADDRESS_PATH])
        assertTrue(band.log.first().startsWith("061${BandSpace.PATH}"))
        assertTrue(band.log.count { it.startsWith("061/user/music0") } == 1)      // the slot's read-back; the address file ("musicaddr") is read first and only written when it differs
    }
    @Test fun acceptsTrackLargerThanOldLimitAndRejectsOverNewLimit() {
        val frames = (7 * 1024 * 1024 / 83) + 1
        val large = ByteArray(80 + 83 * frames)
        track().copyInto(large, endIndex = 80)
        for (i in 0..3) large[8 + i] = (frames ushr (8 * i)).toByte()
        repeat(frames) { val p = 80 + it * 83; large[p] = 0x9c.toByte(); large[p + 1] = 0xbd.toByte(); large[p + 2] = 35 }
        MusicTransfer.validateTrack(large)
        assertThrows(Exception::class.java) { MusicTransfer.validateTrack(ByteArray(MusicTransfer.SLOT_BYTES + 1)) }
    }
    @Test fun noSpaceReadingDoesNotBlockTheSend() {
        val band = MockBand()
        send(band)
        assertArrayEquals(track(), band.files["/user/music002.f3sb"])
    }
    @Test fun refusesWhenTheBackgroundReadingShowsTooLittleSpace() {
        for (measurement in listOf(probe(1, 5_000_000, 90_000_000), probe(1, 0, 90_000_000))) {
            val band = MockBand(mutableMapOf(BandSpace.PATH to measurement))
            assertThrows(Exception::class.java) { send(band) }
            assertTrue(band.log.none { it == "300" })
        }
    }
    @Test fun singleDeviceUsesNandSpace() {
        val band = MockBand(mutableMapOf(BandSpace.PATH to "SP1 0\nuser -1 -1\nnand 20000000 100000000\n".toByteArray()))
        send(band)
        assertNotNull(band.files["/user/music002.f3sb"])
    }
    @Test fun rejectsBadTrackAndAddressBeforeWriting() {
        val band = MockBand(mutableMapOf(BandSpace.PATH to probe(1, 20_000_000, 1)))
        assertThrows(Exception::class.java) { MusicTransfer.sendFiles(client(band), track().copyOf(85), 0, "AB:CD:EF:12:34:56") }
        assertThrows(Exception::class.java) { MusicTransfer.sendFiles(client(band), track(), 0, "incorrect") }
        assertTrue(band.log.none { it == "300" })
        assertEquals("r:AB:CD:EF:12:34:56", String(MusicTransfer.addressBytes("R:ab:cd:ef:12:34:56")))
    }

    private fun trackHeader(title: String) = ByteArray(80).also { "F3SB".toByteArray().copyInto(it); it[4] = 2; it[5] = 0xFD.toByte(); it[6] = 35; it[7] = 1; it[8] = 10; it[12] = 240.toByte(); title.toByteArray().copyInto(it, 16) }
    private val ADDR = "ab:cd:ef:12:34:56"
    private fun writes(band: MockBand) = band.log.filter { it.startsWith("33bin,") }

    @Test fun expectEmptyRefusesANonEmptyDestinationWithoutWritingAnything() {
        val band = MockBand(mutableMapOf("/user/music002.f3sb" to trackHeader("Keep me") + ByteArray(900)))
        val before = band.files["/user/music002.f3sb"]!!.copyOf()
        var beforeRan = false
        val e = assertThrows(BandFiles.BandException::class.java) { MusicTransfer.sendFiles(client(band), track(), 2, ADDR, expectEmpty = true, before = { beforeRan = true }) }
        assertTrue(e.message, e.message!!.contains("Slot 3 now holds a song"))
        assertFalse(beforeRan); assertTrue(writes(band).isEmpty())
        assertArrayEquals(before, band.files["/user/music002.f3sb"]); assertNull(band.files[MusicTransfer.ADDRESS_PATH])
    }

    @Test fun expectEmptyAcceptsAMissingOrClearedDestination() {
        for (existing in listOf<ByteArray?>(null, MusicBand.TOMBSTONE.copyOf())) {
            val band = MockBand(mutableMapOf<String, ByteArray>().also { if (existing != null) it["/user/music002.f3sb"] = existing })
            MusicTransfer.sendFiles(client(band), track(), 2, ADDR, expectEmpty = true)
            assertArrayEquals(track(), band.files["/user/music002.f3sb"])
        }
    }

    @Test fun expectEmptyRejectsShortAndZeroLengthFiles() {
        for (existing in listOf(ByteArray(0), ByteArray(7), ByteArray(79))) {
            val band = MockBand(mutableMapOf(MusicTransfer.path(2) to existing))
            assertThrows(MusicBand.ListingChanged::class.java) { MusicTransfer.sendFiles(client(band), track(), 2, ADDR, expectEmpty = true) }
            assertTrue(writes(band).isEmpty())
            assertArrayEquals(existing, band.files[MusicTransfer.path(2)])
        }
    }

    @Test fun strictClearedSlotRejectsMissingAndOtherShortData() {
        for (existing in listOf<ByteArray?>(null, ByteArray(0), ByteArray(8))) {
            val band = MockBand(mutableMapOf<String, ByteArray>().also { if (existing != null) it[MusicTransfer.path(2)] = existing })
            var beforeRan = false
            assertThrows(MusicBand.ListingChanged::class.java) {
                MusicTransfer.sendFiles(client(band), track(), 2, ADDR, requireTombstone = true, before = { beforeRan = true })
            }
            assertFalse(beforeRan); assertTrue(writes(band).isEmpty())
        }
        val band = MockBand(mutableMapOf(MusicTransfer.path(2) to MusicBand.TOMBSTONE.copyOf()))
        MusicTransfer.sendFiles(client(band), track(), 2, ADDR, requireTombstone = true)
        assertArrayEquals(track(), band.files[MusicTransfer.path(2)])
        assertEquals(2, band.log.count { it.startsWith("061" + MusicTransfer.path(2)) })
    }

    @Test fun queueCanSkipAlreadySynchronizedAddressButStillVerifiesSong() {
        val band = MockBand(mutableMapOf(MusicTransfer.ADDRESS_PATH to MusicTransfer.addressBytes(ADDR)))
        MusicTransfer.sendFiles(client(band), track(), 2, ADDR, syncAddress = false)
        assertFalse(band.log.any { it.startsWith("061" + MusicTransfer.ADDRESS_PATH) })
        assertTrue(band.log.any { it.startsWith("061" + MusicTransfer.path(2)) })
        assertArrayEquals(track(), band.files[MusicTransfer.path(2)])
    }

    @Test fun consecutiveSongsReuseCompletedSessionAndStillCheckDestinations() {
        val band = MockBand(mutableMapOf(MusicTransfer.path(1) to MusicBand.TOMBSTONE.copyOf()))
        val files = client(band)
        val tmp = java.io.File.createTempFile("music-batch", ".f3sb")
        try {
            tmp.writeBytes(track())
            MusicTransfer.sendInSession(files, tmp, 0, ADDR, {}, true, activity = {}) {}
            MusicTransfer.sendInSession(files, tmp, 1, ADDR, {}, false, activity = {}) {}
            assertArrayEquals(track(), band.files[MusicTransfer.path(0)])
            assertArrayEquals(track(), band.files[MusicTransfer.path(1)])
            for (slot in 0..1) assertEquals(2, band.log.count { it.startsWith("061" + MusicTransfer.path(slot)) })
            val before = writes(band).size
            assertThrows(MusicBand.ListingChanged::class.java) {
                MusicTransfer.sendInSession(files, tmp, 1, ADDR, {}, false, activity = {}) {}
            }
            assertEquals(before, writes(band).size)
        } finally { tmp.delete() }
    }

    @Test fun refreshHintUsesOnlyOneFixedBoundedFile() {
        val band = MockBand()
        val token = ByteArray(8) { it.toByte() }
        MusicTransfer.requestRefreshFiles(client(band), token)
        assertArrayEquals("MRF1".toByteArray() + token, band.files[MusicTransfer.REFRESH_PATH])
        assertEquals(1, writes(band).size)
        assertThrows(IllegalArgumentException::class.java) { MusicTransfer.requestRefreshFiles(client(band), ByteArray(7)) }
    }

    @Test fun withoutExpectEmptyAnExistingSongIsOverwrittenAsBefore() {
        val band = MockBand(mutableMapOf("/user/music002.f3sb" to trackHeader("Old") + ByteArray(900)))
        send(band)
        assertArrayEquals(track(), band.files["/user/music002.f3sb"])
    }

    @Test fun checkSpaceFalseSkipsTheSpaceReadingEvenWhenItWouldRefuse() {
        val tight = { MockBand(mutableMapOf(BandSpace.PATH to probe(1, 5_000_000, 90_000_000))) }
        assertThrows(BandFiles.BandException::class.java) { MusicTransfer.sendFiles(client(tight()), track(), 2, ADDR) }
        val band = tight()
        MusicTransfer.sendFiles(client(band), track(), 2, ADDR, checkSpace = false)
        assertArrayEquals(track(), band.files["/user/music002.f3sb"])
        assertTrue(band.log.none { it.startsWith("061${BandSpace.PATH}") })
    }

    @Test fun beforeRunsOnTheSessionAfterTheChecksAndBeforeTheFirstWrite() {
        val band = MockBand(mutableMapOf("/user/music002.f3sb" to MusicBand.TOMBSTONE.copyOf()))
        var calls = 0; var writesSeen = -1; var destReadSeen = false
        MusicTransfer.sendFiles(client(band), track(), 2, ADDR, expectEmpty = true, before = { f ->
            calls++; writesSeen = writes(band).size; destReadSeen = band.log.any { it.startsWith("061/user/music002") }
            assertNotNull(f)
        })
        assertEquals(1, calls); assertEquals(0, writesSeen); assertTrue(destReadSeen)
        assertArrayEquals(track(), band.files["/user/music002.f3sb"])
    }

    @Test fun aFailingBeforeStopsTheSendWithoutWritingTheSongOrTheAddress() {
        val band = MockBand()
        assertThrows(BandFiles.BandException::class.java) { MusicTransfer.sendFiles(client(band), track(), 2, ADDR, before = { throw BandFiles.BandException("playlist not updated") }) }
        assertTrue(writes(band).isEmpty()); assertTrue(band.files.isEmpty())
    }

    @Test fun anAddressFileAlreadyOnTheBandIsNotWrittenAgain() {
        val band = MockBand(mutableMapOf(MusicTransfer.ADDRESS_PATH to "AB:CD:EF:12:34:56".toByteArray()))
        send(band)
        assertEquals(listOf("33bin,/user/music002.f3sb"), writes(band).map { it.substringBeforeLast(",") })
        val other = MockBand(mutableMapOf(MusicTransfer.ADDRESS_PATH to "00:00:00:00:00:00".toByteArray()))
        send(other)
        assertEquals(2, writes(other).size); assertArrayEquals("AB:CD:EF:12:34:56".toByteArray(), other.files[MusicTransfer.ADDRESS_PATH])
    }

    // ---- hybrid check: band hash with read-back fallback ----
    private class FakeClock { var t = 0L; fun now() = t; fun sleep(ms: Long) { t += ms } }
    private fun hybrid(band: MockBand, slot: Int): MusicHashVerify.Batch {
        val batch = MusicHashVerify.Batch(byteArrayOf(5, 6, 7, 8))
        MusicTransfer.sendFiles(client(band), track(), slot, ADDR, checkSpace = false, hash = batch)
        return batch
    }

    @Test fun hybridSendWritesRequestAndSkipsReadBackWhenTheBandHashMatches() {
        val band = MockBand()
        val batch = hybrid(band, 2)
        assertArrayEquals(track(), band.files[MusicTransfer.path(2)])
        assertArrayEquals(MusicHashVerify.buildRequest(batch.token(1), listOf(2)), band.files[MusicHashVerify.REQUEST_PATH])
        band.files[MusicHashVerify.RESULT_PATH] = bandHashResult(batch.token(1), listOf(Triple(2, MusicHashVerify.Status.DONE, track())))
        val c = FakeClock()
        val r = MusicTransfer.settleBatch(client(band), batch, now = c::now, sleep = c::sleep)
        assertEquals(listOf(2), r.byHash); assertTrue(r.byReadBack.isEmpty()); assertNull(r.failure())
        assertEquals(0, band.log.count { it.startsWith("061" + MusicTransfer.path(2)) })   // no read-back of the song
        assertEquals(0L, c.t)
    }

    @Test fun hybridMismatchIsAFailureAndNeverReadBack() {
        val band = MockBand()
        val batch = hybrid(band, 2)
        band.files[MusicHashVerify.RESULT_PATH] = bandHashResult(batch.token(1), listOf(Triple(2, MusicHashVerify.Status.DONE, track().copyOf(100))))
        val r = MusicTransfer.settleBatch(client(band), batch, now = FakeClock()::now, sleep = {})
        assertTrue(r.verified.isEmpty())
        assertTrue(r.mismatches[2] is MusicHashVerify.SlotOutcome.SizeMismatch)
        assertNotNull(r.failure())
        assertEquals(0, band.log.count { it.startsWith("061" + MusicTransfer.path(2)) })
    }

    @Test fun hybridFallsBackToReadBackWithoutAnAnswer() {
        val band = MockBand(mutableMapOf(MusicHashVerify.RESULT_PATH to bandHashResult(byteArrayOf(1, 1, 1, 1, 1, 0, 0, 0), emptyList())))   // an older batch's file
        val batch = hybrid(band, 4)
        val c = FakeClock()
        val r = MusicTransfer.settleBatch(client(band), batch, now = c::now, sleep = c::sleep)
        assertEquals(listOf(4), r.byReadBack); assertTrue(r.byHash.isEmpty())
        assertEquals(1, band.log.count { it.startsWith("061" + MusicTransfer.path(4)) })
        assertEquals(MusicHashVerify.Settle.ACK_MS, c.t)
        // a corrupted stored file fails the read-back
        val bad = MockBand(); val b2 = hybrid(bad, 4); bad.files[MusicTransfer.path(4)] = track().also { it[90] = 0x55 }
        bad.files[MusicHashVerify.RESULT_PATH] = bandHashResult(b2.token(1), listOf(Triple(4, MusicHashVerify.Status.FAILED, null)))
        assertThrows(BandFiles.BandException::class.java) { MusicTransfer.settleBatch(client(bad), b2, now = FakeClock()::now, sleep = {}) }
    }
}
