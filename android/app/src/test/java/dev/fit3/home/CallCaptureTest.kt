package dev.fit3.home

import dev.fit3.home.CallCapture.Source
import org.junit.Assert.*
import org.junit.Test

class CallCaptureTest {
    private fun note(type: Int? = 1, category: String? = "call", full: Boolean = true, person: String? = null, title: String? = null, people: String? = null, key: String = "k") =
        WhatsAppCallSelection.Input("com.whatsapp", key, category, type, full, person, title, people)

    @Test fun recordsNameAndWhereItCameFrom() {
        for ((input, want) in listOf(note(person = "Ana", title = "T") to ("Ana" to Source.PERSON), note(person = "WhatsApp", title = "Bia") to ("Bia" to Source.TITLE),
            note(people = "Caio") to ("Caio" to Source.PEOPLE), note(title = "WhatsApp") to (null to Source.NONE))) {
            val c = CallCapture(); c.seen(input, 5)
            assertEquals(want, c.last!!.name to c.last!!.source); assertTrue(c.last!!.incoming)
        }
    }
    @Test fun ignoresMessagesAndExplainsRejectedCalls() {
        val c = CallCapture()
        c.seen(note(type = null, category = "msg", title = "Ana"), 1); assertNull(c.last)
        c.seen(note(type = null, full = false, title = "Ana"), 2)
        assertFalse(c.last!!.incoming); assertFalse(c.last!!.fullScreen); assertNull(c.last!!.name)
    }
    @Test fun answeringDoesNotHideTheRingingCall() {
        val c = CallCapture()
        c.seen(note(person = "Ana"), 100); c.seen(note(type = 2, person = "Ana"), 200)
        assertEquals("Ana", c.last!!.name)
        c.seen(note(type = 2), 100 + CallCapture.KEEP_MS); assertFalse(c.last!!.incoming)
    }
    @Test fun aRejectedPhoneCallShowsAfterAWhatsAppOne() {
        val c = CallCapture()
        c.seen(note(person = "Ana"), 100); c.seen(note(type = null, full = false, key = "p").copy(phone = true), 200)
        assertFalse(c.last!!.incoming); assertTrue(c.last!!.phone)
    }
    @Test fun repostKeepsTheFirstTimeAndANewCallDoesNot() {
        val c = CallCapture()
        c.seen(note(), 100); c.seen(note(person = "Ana"), 300)
        assertEquals(100L, c.last!!.atMs); assertEquals("Ana", c.last!!.name)
        c.ended("k"); c.seen(note(person = "Ana"), 900); assertEquals(900L, c.last!!.atMs)
    }
}
