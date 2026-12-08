package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class HomeLayoutModelTest {
    @Test fun localPreferencesRoundTripAndAreNotAcceptedAsBandLayout() {
        val data = HomeLayoutModel.encode(HomeLayoutModel.default)
        assertEquals(56, data.size)
        assertEquals("HCL1", String(data.copyOfRange(0, 4), Charsets.US_ASCII))
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.decode(data) }
        assertEquals(HomeLayoutModel.default, HomeLayoutModel.loadString(HomeLayoutModel.saveString(HomeLayoutModel.default)))
    }
    @Test fun bandBadgesFollowScenesAfterReorderingAndRemoval() {
        val cells = listOf(HomeLayoutModel.Cell(10, 0), HomeLayoutModel.Cell(1, 0)) + List(22) { HomeLayoutModel.empty }
        val bytes = HomeLayoutModel.encodeBand(cells, mapOf(1 to 1, 10 to 258))
        assertEquals(HomeLayoutModel.BAND_SIZE, bytes.size)
        assertEquals("HCL2", String(bytes.copyOfRange(0, 4), Charsets.US_ASCII))
        assertEquals(2, bytes[52].toInt() and 255)
        assertEquals(1, bytes[53].toInt() and 255)
        assertEquals(0, bytes[56].toInt())
        assertEquals(cells, HomeLayoutModel.decode(bytes))
        val alone = listOf(cells[0]) + List(23) { HomeLayoutModel.empty }
        assertEquals(2, HomeLayoutModel.encodeBand(alone, mapOf(10 to 258))[52].toInt() and 255)
        bytes[53] = 0
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.decode(bytes) }
    }
    @Test fun rejectsCorruptionAndInvalidCombinations() {
        val data = HomeLayoutModel.encodeBand(HomeLayoutModel.default, emptyMap()); data[4] = 3
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.decode(data) }
        val duplicate = HomeLayoutModel.default.toMutableList().apply { this[9] = this[0] }
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.encode(duplicate) }
        val halfEmpty = HomeLayoutModel.default.toMutableList().apply { this[9] = HomeLayoutModel.Cell(255, 0) }
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.encode(halfEmpty) }
        val wrongOff = HomeLayoutModel.default.toMutableList().apply { this[7] = HomeLayoutModel.Cell(8, 0) }
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.encode(wrongOff) }
        val wrongIcon = HomeLayoutModel.default.toMutableList().apply { this[0] = HomeLayoutModel.Cell(1, 7) }
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.encode(wrongIcon) }
    }
    @Test fun newButtonsUseFreeCommandsAndReserveAllOff() {
        val cells = HomeLayoutModel.default
        assertEquals(9, HomeLayoutModel.nextCommand(cells, 8))
        assertNull(HomeLayoutModel.nextCommand(cells, 7))
        assertEquals(8, HomeLayoutModel.nextCommand(cells.toMutableList().apply { this[7] = HomeLayoutModel.empty }, 7))
    }
}
