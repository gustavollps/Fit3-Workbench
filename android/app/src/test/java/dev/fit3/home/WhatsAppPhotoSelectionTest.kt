package dev.fit3.home

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class WhatsAppPhotoSelectionTest {
    private fun image(uri: String?, time: Long = 1, pkg: String = "com.whatsapp", summary: Boolean = false,
                      mime: String? = "image/jpeg", content: Boolean = true) =
        WhatsAppPhotoSelection.Candidate(pkg, summary, mime, content, time, uri)

    @Test fun choosesNewestImageAcrossConversations() {
        assertEquals("new", WhatsAppPhotoSelection.latest(sequenceOf(image("old", 3), image("new", 8), image("middle", 5))))
    }
    @Test fun ignoresSummariesOtherAppsAndNonImages() {
        assertEquals("valid", WhatsAppPhotoSelection.latest(sequenceOf(image("valid"), image("summary", 9, summary = true),
            image("other", 10, pkg = "other.app"), image("video", 11, mime = "video/mp4"), image("file", 12, content = false))))
    }
    @Test fun noImageUriReturnsNull() {
        assertNull(WhatsAppPhotoSelection.latest(sequenceOf(image(null), image("summary", summary = true))))
        assertNull(WhatsAppPhotoSelection.latest(emptySequence<WhatsAppPhotoSelection.Candidate<String>>()))
    }
    @Test fun acceptsBusinessWhatsApp() {
        assertEquals("business", WhatsAppPhotoSelection.latest(sequenceOf(image("business", pkg = "com.whatsapp.w4b"))))
    }
    @Test fun ignoresOwnNotifications() {
        assertNull(WhatsAppPhotoSelection.latest(sequenceOf(image("own", pkg = "dev.fit3.home"))))
    }
    @Test fun exactMatchDoesNotSelectNewerConversationOrMessage() {
        val first = image("first", 1).copy(notificationKey = "conversation-a")
        val later = image("later", 2).copy(notificationKey = "conversation-a")
        val other = image("other", 1).copy(notificationKey = "conversation-b")
        assertEquals("first", WhatsAppPhotoSelection.exact(sequenceOf(first, later, other), "conversation-a", 1))
        assertNull(WhatsAppPhotoSelection.exact(sequenceOf(first, later, other), "missing", 1))
        assertNull(WhatsAppPhotoSelection.exact(sequenceOf(first, later, other), "conversation-a", 3))
    }
    @Test fun exactMatchRejectsAmbiguousOrInvalidImages() {
        val first = image("first", 1).copy(notificationKey = "key")
        val second = image("second", 1).copy(notificationKey = "key")
        assertNull(WhatsAppPhotoSelection.exact(sequenceOf(first, second), "key", 1))
        assertEquals("first", WhatsAppPhotoSelection.exact(sequenceOf(first, first), "key", 1))
        assertNull(WhatsAppPhotoSelection.exact(sequenceOf(first.copy(summary = true)), "key", 1))
        assertNull(WhatsAppPhotoSelection.exact(sequenceOf(first.copy(notificationKey = "")), "", 1))
    }
    @Test fun timestampRequestChoosesOnlyOneMatchingRealWhatsAppImage() {
        val first = image("first", 100).copy(notificationKey = "a")
        val second = image("second", 200).copy(notificationKey = "a")
        val own = image("test", 100L, pkg = "dev.fit3.home")
        assertEquals("first", WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, second, own), 100))
        assertEquals("second", WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, second), 200))
        assertNull(WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, second), 300))
        assertNull(WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(own), 100))
        assertNull(WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(image("zero", 0)), 0))
    }
    @Test fun timestampRequestRejectsAnyMatchingMessageCollision() {
        val first = image("same", 100).copy(notificationKey = "a")
        val other = image("other", 100).copy(notificationKey = "b")
        assertNull(WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, other), 100))
        assertEquals("same", WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, first), 100))
        assertNull(WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, other.copy(mime = "text/plain", uri = null)), 100))
        assertEquals("same", WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, other.copy(summary = true)), 100))
    }
    @Test fun albumChoosesLastImageWithinMatchedNotification() {
        val first = image("first", 100).copy(notificationKey = "a", titles = listOf("Alice"))
        val last = image("last", 100).copy(notificationKey = "a", titles = listOf("Alice"))
        val other = image("other", 100).copy(notificationKey = "b", titles = listOf("Bob"))
        val alice = WhatsAppPhotoSelection.fingerprint("Alice")
        assertEquals("last", WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, last), 100))
        assertEquals("last", WhatsAppPhotoSelection.atTimeWithHints(sequenceOf(first, last), 100, 0, 0))
        assertEquals("last", WhatsAppPhotoSelection.atTimeWithHints(sequenceOf(first, last, other), 100, alice, 0))
        assertNull(WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, last, other), 100))
        assertNull(WhatsAppPhotoSelection.uniqueAtTime(sequenceOf(first, last.copy(mime = "text/plain")), 100))
    }
    @Test fun captionHashUsesFortyUnicodeCodePoints() {
        assertEquals(0xd01a508dL, WhatsAppPhotoSelection.textFingerprint("A".repeat(45)))
        assertEquals(0xaa66835eL, WhatsAppPhotoSelection.textFingerprint("é".repeat(39) + "📷suffix"))
        assertEquals(0x6066a762L, WhatsAppPhotoSelection.textFingerprint("prefix 📷 café"))
        val a = image("a", 100).copy(text = "A".repeat(40) + "first")
        val b = image("b", 100).copy(text = "B".repeat(40) + "second")
        assertEquals("a", WhatsAppPhotoSelection.atTimeWithHints(sequenceOf(a, b), 100, 0, 0xd01a508dL))
        val samePrefix = image("same", 100).copy(text = "A".repeat(40) + "different")
        assertNull(WhatsAppPhotoSelection.atTimeWithHints(sequenceOf(a, samePrefix), 100, 0, 0xd01a508dL))
    }
    @Test fun hintsDisambiguateSameTimestampButUniqueStillWorksWhenMetadataDiffers() {
        val first = image("first", 100).copy(titles = listOf("Alice"), text = "caption")
        val other = image("other", 100).copy(titles = listOf("Bob"), text = "other")
        val title = WhatsAppPhotoSelection.fingerprint("Alice")
        val caption = WhatsAppPhotoSelection.fingerprint("caption")
        assertEquals("first", WhatsAppPhotoSelection.atTimeWithHints(sequenceOf(first, other), 100, title, caption))
        assertEquals("first", WhatsAppPhotoSelection.atTimeWithHints(sequenceOf(first), 100, 0, 0))
        assertNull(WhatsAppPhotoSelection.atTimeWithHints(sequenceOf(first, other), 100, 0, 0))
        assertNull(WhatsAppPhotoSelection.atTimeWithHints(sequenceOf(first, first), 100, title, caption))
        assertEquals(440920331L, WhatsAppPhotoSelection.fingerprint("abc"))
    }
}
