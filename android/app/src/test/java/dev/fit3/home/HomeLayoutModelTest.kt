package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class HomeLayoutModelTest {
    @Test fun defaultRoundTripsAndHasBoundedFile() {
        val data = HomeLayoutModel.encode(HomeLayoutModel.default)
        assertEquals(56, data.size)
        assertEquals("HCL1", String(data.copyOfRange(0, 4), Charsets.US_ASCII))
        assertEquals(HomeLayoutModel.default, HomeLayoutModel.decode(data))
        assertEquals(HomeLayoutModel.default, HomeLayoutModel.loadString(HomeLayoutModel.saveString(HomeLayoutModel.default)))
    }
    @Test fun bandBadgesFollowScenesAfterReorderingAndRemoval() {
        val cells = listOf(HomeLayoutModel.Cell(10, 0), HomeLayoutModel.Cell(1, 0)) + List(22) { HomeLayoutModel.empty }
        val bytes = HomeLayoutModel.encodeBand(cells, mapOf(1 to 1, 10 to 258))
        assertEquals(HomeLayoutModel.BAND_SIZE, bytes.size)
        assertEquals("HCL3", String(bytes.copyOfRange(0, 4), Charsets.US_ASCII))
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
        val data = HomeLayoutModel.encode(HomeLayoutModel.default); data[4] = 3
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.decode(data) }
        val duplicate = HomeLayoutModel.default.toMutableList().apply { this[9] = this[0] }
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.encode(duplicate) }
        val halfEmpty = HomeLayoutModel.default.toMutableList().apply { this[9] = HomeLayoutModel.Cell(255, 0) }
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.encode(halfEmpty) }
        val wrongOff = HomeLayoutModel.default.toMutableList().apply { this[7] = HomeLayoutModel.Cell(8, 0) }
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.encode(wrongOff) }
        val secondOff = HomeLayoutModel.default.toMutableList().apply { this[8] = HomeLayoutModel.Cell(9, 7) }
        assertEquals(secondOff, HomeLayoutModel.decode(HomeLayoutModel.encodeBand(secondOff, mapOf(9 to 2))))
        assertEquals(2, HomeLayoutModel.encodeBand(secondOff, mapOf(9 to 2))[84].toInt())
    }
    @Test fun newButtonsUseFreeCommandsAndReserveAllOff() {
        val cells = HomeLayoutModel.default
        assertEquals(9, HomeLayoutModel.nextCommand(cells, 8))
        assertEquals(9, HomeLayoutModel.nextCommand(cells, 7))
        assertEquals(8, HomeLayoutModel.nextCommand(cells.toMutableList().apply { this[7] = HomeLayoutModel.empty }, 7))
    }
    @Test fun genericAndCustomNamesRoundTripAndRejectCollisions() {
        val cells = listOf(HomeLayoutModel.Cell(9, 14), HomeLayoutModel.Cell(10, 0)) + List(22) { HomeLayoutModel.empty }
        val generic = HomeLayoutModel.Generic(11, "Projector", "Start", "Stop")
        val bytes = HomeLayoutModel.encodeBand(cells, emptyMap(), mapOf(9 to generic), mapOf(10 to "Kitchen dim"))
        assertEquals(cells, HomeLayoutModel.decode(bytes))
        assertEquals(mapOf(9 to generic), HomeLayoutModel.decodeGeneric(bytes, cells))
        assertEquals(mapOf(10 to "Kitchen dim"), HomeLayoutModel.decodeNames(bytes, cells))
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.encodeBand(cells, emptyMap(), mapOf(9 to generic.copy(off = 10))) }
        assertThrows(IllegalArgumentException::class.java) { HomeLayoutModel.encodeBand(cells, emptyMap(), mapOf(9 to generic.copy(name = "🔥"))) }
    }
}
