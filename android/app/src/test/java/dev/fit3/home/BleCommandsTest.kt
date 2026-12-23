package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BleCommandsTest {
    @Test fun parsesValid() {
        val p = BleCommands.parse("F3C1:0A:07")!!
        assertEquals(0x0A, p.id); assertEquals(7, p.device)
        assertEquals(0xFF, BleCommands.parse("F3C1:FF:24")!!.id)
        assertEquals(1, BleCommands.parse("F3C1:00:01")!!.device)
    }

    @Test fun rejectsInvalid() {
        for (t in listOf("F3C2:00:01", "F3C0:00:01", "f3c1:00:01", "F3C1:00:00", "F3C1:00:25", "F3C1:0G:01", "F3C1:0a:01", "F3C1:00:0x",
            "F3C1:00:01 ", "F3C1:00:01\n", "F3C1:00:011", "F3C1:00:1", "F3C1:0:01", "F3C1:00", "", "F3C1-00-01", "F3C1:00:-1", "F3C1:+0:01"))
            assertNull("'$t'", BleCommands.parse(t))
    }

    @Test fun dedupeWithinWindowOnArrivalTime() {
        var now = 1000L
        val c = BleCommands { now }
        val first = c.accept("F3C1:01:03")!!
        assertEquals(1000L, first.arrivedAt)
        now = 1000L + 14_999; assertNull(c.accept("F3C1:01:03"))
        assertEquals(1, c.duplicates)
        // A different device or id is not a repeat.
        assertNotNull(c.accept("F3C1:01:04")); assertNotNull(c.accept("F3C1:02:03"))
        // The window is measured from the accepted arrival (the dropped repeat does not extend it).
        now = 1000L + 15_000; assertNotNull(c.accept("F3C1:01:03"))
    }

    @Test fun malformedCountedNotAccepted() {
        val c = BleCommands { 0L }
        assertNull(c.accept("F3C1:00:99")); assertNull(c.accept("junk"))
        assertEquals(2, c.ignored)
    }

    @Test fun idWrapAndRingOfSixteen() {
        var now = 0L
        val c = BleCommands { now }
        // 17 distinct ids inside the window: the oldest (id 0) falls out of the ring, so its repeat is accepted again.
        for (i in 0..16) { now += 100; assertNotNull(c.accept("F3C1:%02X:05".format(i))) }
        now += 100; assertNotNull("id 0 left the 16-entry ring", c.accept("F3C1:00:05"))
        // id 2 is still in the ring.
        now += 100; assertNull(c.accept("F3C1:02:05"))
        // The 8-bit id wraps: 0xFF then 0x00 are different ids; after the window a reused id is accepted.
        now += 20_000
        assertNotNull(c.accept("F3C1:FF:09")); assertNotNull(c.accept("F3C1:00:09"))
        now += 20_000; assertNotNull(c.accept("F3C1:FF:09"))
    }

    @Test fun tombstoneKeyIsPerBucket() {
        assertEquals("ble-0A-07-3", BleCommandRoute.tombstoneKey(10, 7, 45_000L))
        assertEquals(BleCommandRoute.tombstoneKey(10, 7, 45_000L), BleCommandRoute.tombstoneKey(10, 7, 59_999L))
        assertNotEquals(BleCommandRoute.tombstoneKey(10, 7, 45_000L), BleCommandRoute.tombstoneKey(10, 7, 60_000L))
    }

    @Test fun textFrames() {
        val p = BleCommands.parseText("F3C2:0A:GPS ON")!!
        assertEquals(10, p.id); assertEquals("GPS ON", p.text)
        assertEquals("WA PHOTO 1766300000000 0123abcd 89ef0123", BleCommands.parseText("F3C2:00:WA PHOTO 1766300000000 0123abcd 89ef0123")!!.text)
        assertEquals(BleCommands.TEXT_MAX, BleCommands.parseText("F3C2:01:" + "x".repeat(BleCommands.TEXT_MAX))!!.text.length)
        for (t in listOf("F3C2:01:", "F3C2:01", "F3C1:01:GPS ON", "F3C2:0a:GPS ON", "F3C2:0G:GPS ON", "F3C2-01:GPS ON", "F3C2:01:a\nb", "F3C2:01:\u00e9",
            "F3C2:01:" + "x".repeat(BleCommands.TEXT_MAX + 1), "F3C2:00:01")) {
            if (t == "F3C2:00:01") assertEquals("01", BleCommands.parseText(t)!!.text) else assertNull(t, BleCommands.parseText(t))
        }
    }

    @Test fun textDedupe() {
        var now = 1000L
        val c = BleCommands { now }
        assertNotNull(c.acceptText("F3C2:01:PHOTO"))
        assertNull(c.acceptText("F3C2:01:PHOTO")); assertEquals(1, c.duplicates)
        assertNotNull(c.acceptText("F3C2:02:PHOTO"))     // another id
        assertNotNull(c.acceptText("F3C2:01:GPS ON"))    // same id, other text
        assertNotNull(c.accept("F3C1:01:06"))            // Home controls ring is separate by kind
        now += BleCommands.DEDUPE_MS + 1
        assertNotNull(c.acceptText("F3C2:01:PHOTO"))
        assertNull(c.acceptText("F3C2:xx:PHOTO")); assertEquals(1, c.ignored)
    }
}
