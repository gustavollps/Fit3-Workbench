package dev.fit3.home

import dev.fit3.home.PhoneCalls.Event
import org.junit.Assert.*
import org.junit.Test

class PhoneCallsTest {
    @Test fun onlyRingingWithANumberIsACall() {
        assertEquals(Event.Ringing("+15550100"), PhoneCalls.event("RINGING", "+15550100"))
        for (n in listOf(null, "", "user@s.whatsapp.net", "Private")) assertEquals(Event.Ignore, PhoneCalls.event("RINGING", n))
        assertEquals(Event.Ignore, PhoneCalls.event(null, "+15550100"))
    }
    @Test fun answeredAndHungUpBothEndTheRinging() {
        assertEquals(Event.Ended, PhoneCalls.event("OFFHOOK", null)); assertEquals(Event.Ended, PhoneCalls.event("IDLE", "+15550100"))
    }
    @Test fun contactNameGoesOutAsAPhoneCall() {
        val c = PhoneCalls.input("Ana")
        assertTrue(WhatsAppCallSelection.isIncoming(c)); assertTrue(c.phone); assertEquals("Ana", WhatsAppCallSelection.callerName(c))
        val seen = CallCapture().apply { seen(c, 1) }.last!!
        assertEquals(CallCapture.Source.CONTACTS, seen.source); assertTrue(seen.phone)
        val unknown = PhoneCalls.input(null)
        assertTrue(WhatsAppCallSelection.isIncoming(unknown)); assertNull(WhatsAppCallSelection.callerName(unknown))
    }
    @Test fun aNumberSavedWithAnotherPrefixIsFoundByItsLastDigits() {
        val incoming = "011955550100"
        for (saved in listOf("+55 11 95555-0100", "95555-0100", "5555-0100", "(11) 5555 0100"))
            assertEquals(saved, "Ana", PhoneCalls.byLastDigits(incoming, listOf("+1 555 0199" to "Bob", saved to "Ana")))
    }
    @Test fun lastDigitsNeverGuess() {
        val incoming = "011955550100"
        assertNull(PhoneCalls.byLastDigits(incoming, emptyList()))
        assertNull(PhoneCalls.byLastDigits(incoming, listOf("555-0100" to "Ana", null to "Bob", "95555-0100" to " ")))       // too short, no number, no name
        assertNull(PhoneCalls.byLastDigits(incoming, listOf("5555-0100" to "Ana", "5555 0100" to "Bob")))
        assertEquals("Ana", PhoneCalls.byLastDigits(incoming, listOf("5555-0100" to "Ana", "55550100" to "Ana")))             // one contact, saved twice
        assertEquals("Bob", PhoneCalls.byLastDigits(incoming, listOf("(21) 95555-0100" to "Ana", "(11) 95555-0100" to "Bob")))  // the longer match wins
        assertNull(PhoneCalls.byLastDigits("190", listOf("190" to "Ana")))
    }
}
