package dev.fit3.home

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class NtfySelectionTest {
    private fun c(whenMs: Long, title: String, text: String, pic: String) = NtfySelection.Candidate(whenMs, title, text, pic)
    private val th = { s: String -> WhatsAppPhotoSelection.fingerprint(s) }
    private val xh = { s: String -> WhatsAppPhotoSelection.textFingerprint(s) }

    @Test fun resolveByTimeAndHashes() {
        val items = listOf(c(100_000, "Topic", "front", "a"), c(100_000, "Topic", "back", "b"), c(200_000, "Topic", "front", "c"))
        assertEquals("a", NtfySelection.resolve(items.asSequence(), 100_000, th("Topic"), xh("front")))
        assertEquals("b", NtfySelection.resolve(items.asSequence(), 100_500, th("Topic"), xh("back")))
        assertEquals("c", NtfySelection.resolve(items.asSequence(), 200_000, th("Topic"), xh("front")))
    }
    @Test fun ambiguousOrUnmatchedTimeResolvesToNothing() {
        val items = listOf(c(100_000, "Topic", "front", "a"), c(100_000, "Topic", "back", "b"))
        assertNull(NtfySelection.resolve(items.asSequence(), 100_000, null, null))                 // two in the same second, no hash to tell them apart
        assertNull(NtfySelection.resolve(items.asSequence(), 150_000, th("Topic"), xh("front")))     // no notification near that time
        assertNull(NtfySelection.resolve(items.asSequence(), 0, th("Topic"), xh("front")))
    }
    @Test fun singleNearNotificationWinsWithoutHashes() {
        assertEquals("a", NtfySelection.resolve(sequenceOf(c(100_000, "x", "y", "a"), c(500_000, "x", "y", "b")), 101_000, null, null))
    }
    @Test fun requestParse() {
        val r = Notifications.ntfyPhotoRequest("NTFY PHOTO 1700000000000 0123abcd 89abcdef")!!
        assertEquals(1700000000000L, r.time); assertEquals(0x0123abcdL, r.titleHash); assertEquals(0x89abcdefL, r.textHash)
        assertNull(Notifications.ntfyPhotoRequest("NTFY PHOTO 1700000000000")); assertNull(Notifications.ntfyPhotoRequest("NTFY PHOTO 0 0123abcd 89abcdef"))
        assertNull(Notifications.ntfyPhotoRequest("WA PHOTO 1 0123abcd 89abcdef"))
    }
}

class NtfyLiveTest {
    private fun e(t: Long, title: String, text: String, pic: Boolean = true) = NtfyLive.Entry(t, title, text, pic)
    private fun u32(b: ByteArray, at: Int) = (0..3).fold(0L) { a, i -> a or ((b[at + i].toLong() and 0xff) shl (8 * i)) }

    @Test fun foldKeepsPrintableAsciiOnly() {
        assertEquals("Build server: finished", NtfyLive.fold("\uD83D\uDCBB Build server: finished"))
        assertEquals("Acao a", NtfyLive.fold("A\u00e7\u00e3o  a"))
        assertEquals("", NtfyLive.fold(null))
    }
    @Test fun labelsDropTheWordsEveryEntryStartsWith() {
        val l = NtfyLive.labels(listOf(e(2, "t", "Build finished on Alpha runner (job 3) (3% slower)."), e(1, "t", "Build finished on Beta runner / nightly (job 2)")))
        assertEquals(listOf("Alpha runner (job 3) (3% slower).", "Beta runner / nightly (job 2)"), l)
        assertEquals(listOf("Build finished on Alpha runner"), NtfyLive.labels(listOf(e(1, "t", "Build finished on Alpha runner"))))   // one entry: nothing stripped, only truncated
    }
    @Test fun labelsMarkEntriesWithoutPictureAndFallBackToTheTitle() {
        assertEquals(listOf("- hello", "Topic"), NtfyLive.labels(listOf(e(2, "x", "hello", false), e(1, "Topic", ""))))
        assertEquals(39, NtfyLive.labels(listOf(e(1, "t", "a".repeat(80)))).single().length)
    }
    @Test fun encodeNewestFirstWithNonceHashesAndBound() {
        val old = e(1_700_000_000_000L, "Topic", "old"); val new = e(1_700_000_005_000L, "Topic", "new")
        val b = NtfyLive.encode(0xa05b, listOf(old, new))
        assertEquals("NLV1", String(b, 0, 4)); assertEquals(0x5b, b[4].toInt() and 0xff); assertEquals(0xa0, b[5].toInt() and 0xff)
        assertEquals(2, b[6].toInt()); assertEquals(0, b[7].toInt()); assertEquals(8 + 2 * NtfyLive.ITEM_BYTES, b.size)
        assertEquals(1_700_000_005_000L, u32(b, 8) or (u32(b, 12) shl 32))
        assertEquals(WhatsAppPhotoSelection.fingerprint("Topic"), u32(b, 16)); assertEquals(WhatsAppPhotoSelection.textFingerprint("new"), u32(b, 20))
        assertEquals("new", String(b, 24, 3))
        assertEquals(8 + NtfyLive.MAX * NtfyLive.ITEM_BYTES, NtfyLive.encode(1, (1..30).map { e(it.toLong(), "a", "n$it") }).size)
        assertEquals(1, NtfyLive.encode(1, emptyList(), noAccess = true)[7].toInt())
    }
    @Test fun listRequestParse() {
        assertEquals(0xa05b, Notifications.ntfyListNonce("NTFY LIST a05b"))
        assertNull(Notifications.ntfyListNonce("NTFY LIST a05")); assertNull(Notifications.ntfyListNonce("NTFY LIST A05B")); assertNull(Notifications.ntfyListNonce("NTFY PHOTO a05b"))
    }
    @Test fun exactTimeBeatsANearerNeighbourWithoutHashes() {
        val items = listOf(NtfySelection.Candidate(100_000, "a", "x", "one"), NtfySelection.Candidate(101_000, "a", "x", "two"))
        assertEquals("two", NtfySelection.resolve(items.asSequence(), 101_000, null, null))
    }
}
