package dev.fit3.home

import dev.fit3.home.WhatsAppCallSelection.Input
import org.junit.Assert.*
import org.junit.Test

class WhatsAppCallSelectionTest {
    private fun call(pkg: String = "com.whatsapp", category: String? = "call", type: Int? = 1, fullScreen: Boolean = true,
                     person: String? = "Alice", title: String? = null, people: String? = null, key: String = "k") =
        Input(pkg, key, category, type, fullScreen, person, title, people)

    @Test fun acceptsBothWhatsAppPackagesOnly() {
        assertTrue(WhatsAppCallSelection.isIncoming(call()))
        assertTrue(WhatsAppCallSelection.isIncoming(call(pkg = "com.whatsapp.w4b")))
        for (pkg in listOf("dev.fit3.home", "org.telegram.messenger", "com.whatsapp.fake", "")) assertFalse(WhatsAppCallSelection.isIncoming(call(pkg = pkg)))
        assertFalse(WhatsAppCallSelection.isIncoming(call(key = "")))
    }

    @Test fun onlyCallTypeOneIsIncoming() {
        assertTrue(WhatsAppCallSelection.isIncoming(call(type = 1, category = null, fullScreen = false)))
        for (type in listOf(0, 2, 3)) assertFalse(WhatsAppCallSelection.isIncoming(call(type = type)))
    }

    @Test fun withoutCallTypeNeedsCallCategoryAndFullScreenIntent() {
        assertTrue(WhatsAppCallSelection.isIncoming(call(type = null)))
        assertFalse(WhatsAppCallSelection.isIncoming(call(type = null, fullScreen = false)))
        assertFalse(WhatsAppCallSelection.isIncoming(call(type = null, category = "msg")))
        assertFalse(WhatsAppCallSelection.isIncoming(call(type = null, category = null)))
    }

    /** The input has no group-summary field on purpose: WhatsApp's call notification is a summary and must be accepted. */
    @Test fun nameOrderIsPersonThenTitleThenPeople() {
        assertEquals("Person", WhatsAppCallSelection.callerName(call(person = "Person", title = "Title", people = "People")))
        assertEquals("Title", WhatsAppCallSelection.callerName(call(person = null, title = "Title", people = "People")))
        assertEquals("Title", WhatsAppCallSelection.callerName(call(person = "  ", title = "Title")))
        assertEquals("People", WhatsAppCallSelection.callerName(call(person = null, title = "", people = "People")))
        assertNull(WhatsAppCallSelection.callerName(call(person = null)))
    }

    @Test fun skipsTheAppName() {
        assertEquals("Bob", WhatsAppCallSelection.callerName(call(person = "WhatsApp", title = "WhatsApp Business", people = "Bob")))
        assertNull(WhatsAppCallSelection.callerName(call(person = " whatsapp ", title = "WhatsApp")))
        assertEquals("WhatsApp Support Ann", WhatsAppCallSelection.clean("WhatsApp Support Ann"))
    }

    @Test fun collapsesWhitespaceAndStripsControls() {
        assertEquals("Ana Maria Silva", WhatsAppCallSelection.clean("  Ana\n\t Maria\u00a0\u00a0Silva \r\n"))
        assertEquals("AnaB", WhatsAppCallSelection.clean("An\u0000a\u0007\u007f\u009fB"))
        assertEquals("+55 11 9999", WhatsAppCallSelection.clean("\u202a+55 11 9999\u202c\u200e"))
        assertNull(WhatsAppCallSelection.clean("\u0001\u0002 "))
        assertNull(WhatsAppCallSelection.clean(null))
    }

    @Test fun capsAtTheUtf8ByteLimitBetweenCodePoints() {
        fun bytes(s: String) = s.toByteArray(Charsets.UTF_8).size
        assertEquals("a".repeat(59), WhatsAppCallSelection.clean("a".repeat(80)))
        val accents = WhatsAppCallSelection.clean("a" + "é".repeat(40))!!
        assertEquals("a" + "é".repeat(29), accents)
        assertEquals(59, bytes(accents))
        val emoji = WhatsAppCallSelection.clean("ab" + "\uD83D\uDCF7".repeat(20))!!
        assertEquals("ab" + "\uD83D\uDCF7".repeat(14), emoji)
        assertEquals(58, bytes(emoji))
        assertEquals("a".repeat(59), WhatsAppCallSelection.clean("a".repeat(59) + " b"))
    }

    @Test fun keepsEmojiJoinerSequences() {
        val family = "\uD83D\uDC69\u200D\uD83D\uDC67"
        assertEquals("Mum $family", WhatsAppCallSelection.clean("Mum $family"))
    }

    @Test fun phoneCallsUseTheSameRulesButSkipGenericTitles() {
        val ringing = call(pkg = "com.samsung.android.incallui", type = null, person = null, title = "Ana").copy(phone = true)
        assertTrue(WhatsAppCallSelection.isIncoming(ringing)); assertFalse(WhatsAppCallSelection.isIncoming(ringing.copy(phone = false)))
        assertFalse(WhatsAppCallSelection.isIncoming(ringing.copy(hasFullScreenIntent = false)))
        assertEquals("Ana", WhatsAppCallSelection.callerName(ringing))
        assertEquals("Bia", WhatsAppCallSelection.callerName(ringing.copy(title = "Incoming call", peopleName = "Bia")))
        assertNull(WhatsAppCallSelection.callerName(ringing.copy(title = "Incoming call")))
        assertEquals("Phone", WhatsAppCallSelection.callerName(call(person = "Phone")))
        assertTrue(WhatsAppCallSelection.isPhone("com.samsung.android.incallui")); assertFalse(WhatsAppCallSelection.isPhone("com.whatsapp"))
    }
}
