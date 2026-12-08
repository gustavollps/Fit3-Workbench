package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class PairedDevicesTest {
    private val buds = BtDevice("Buds", "aa:bb:cc:dd:ee:01", 0x0418)
    private val car = BtDevice("Car", "AA:BB:CC:DD:EE:02", 0x0420)
    private val phone = BtDevice("Pixel", "AA:BB:CC:DD:EE:03", 0x0200)
    private val unknownClass = BtDevice("Mystery", "AA:BB:CC:DD:EE:04", null)

    @Test fun addressValidationAndNormalisation() {
        assertTrue(PairedDevices.isValidAddress(" aa:bb:cc:dd:ee:ff "))
        assertTrue(PairedDevices.isValidAddress("r:AA:BB:CC:DD:EE:FF"))
        assertFalse(PairedDevices.isValidAddress("AA:BB:CC:DD:EE"))
        assertFalse(PairedDevices.isValidAddress("GG:BB:CC:DD:EE:FF"))
        assertEquals("AA:BB:CC:DD:EE:FF", PairedDevices.normalize(" aa:bb:cc:dd:ee:ff "))
        assertEquals("r:AA:BB:CC:DD:EE:FF", PairedDevices.normalize("R:aa:bb:cc:dd:ee:ff"))
        assertNull(PairedDevices.normalize("nope"))
    }

    @Test fun audioFilter() {
        assertTrue(PairedDevices.isAudio(buds))
        assertFalse(PairedDevices.isAudio(car))
        assertFalse(PairedDevices.isAudio(phone))
        assertFalse(PairedDevices.isAudio(unknownClass))
    }

    @Test fun rowsAudioOnlyByDefault() {
        val rows = PairedDevices.rows(listOf(phone, car, buds, unknownClass), false, null)
        assertEquals(listOf("Buds"), rows.map { it.title })
        assertEquals("AA:BB:CC:DD:EE:01", rows[0].address)
    }

    @Test fun showAllSortsAudioFirstThenName() {
        val rows = PairedDevices.rows(listOf(phone, car, buds, unknownClass), true, null)
        assertEquals(listOf("Buds", "Car", "Mystery", "Pixel"), rows.map { it.title })
        assertTrue(rows[0].audio); assertFalse(rows[1].audio)
    }

    @Test fun selectedMatchesIgnoringCase() {
        val rows = PairedDevices.rows(listOf(buds), false, "AA:bb:CC:dd:EE:01")
        assertTrue(rows[0].selected)
    }

    @Test fun duplicatesAndNamelessAndInvalid() {
        val a = BtDevice("Buds", "AA:BB:CC:DD:EE:11", 0x0418)
        val b = BtDevice("buds", "AA:BB:CC:DD:EE:12", 0x0418)
        val dup = BtDevice("Buds", "aa:bb:cc:dd:ee:11", 0x0418)
        val bad = BtDevice("Bad", "zz", 0x0418)
        val anon = BtDevice(null, "AA:BB:CC:DD:EE:13", 0x0418)
        val rows = PairedDevices.rows(listOf(a, b, dup, bad, anon), false, null)
        assertEquals(listOf("Buds", "buds (2)", "Unknown device"), rows.map { it.title })
    }

    @Test fun selectedLabel() {
        assertEquals("No earphones selected yet.", PairedDevices.selectedLabel("", null))
        assertEquals("Buds", PairedDevices.selectedLabel("AA:BB:CC:DD:EE:01", "Buds"))
        assertEquals("Earphones entered by address", PairedDevices.selectedLabel("AA:BB:CC:DD:EE:01", null))
    }
}
