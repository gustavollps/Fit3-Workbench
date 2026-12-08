package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class HomeSceneRegistryTest {
    @Test fun preservesVisibleAssignmentsAndProvidesAllRooms() {
        val cells = listOf(HomeLayoutModel.Cell(9, 0), HomeLayoutModel.Cell(1, 8), HomeLayoutModel.Cell(10, 0)) +
            List(21) { HomeLayoutModel.empty }
        val rows = HomeSceneRegistry.initial(cells, setOf(1, 9, 10, 11))
        assertEquals(HomeSceneRegistry.rooms.toSet(), rows.map { it.icon }.toSet())
        assertEquals(listOf(9, 10), rows.filter { it.icon == 0 }.map { it.command })
        assertEquals(1, rows.first { it.icon == 8 }.command)
        assertFalse(rows.any { it.command == 11 })
        assertEquals(rows.size, rows.count { it.number == 1 } + 1)
    }

    @Test fun allocationSkipsMappedOrphanAndQuarantinedCommands() {
        val rows = HomeSceneRegistry.initial(HomeLayoutModel.default, setOf(9))
        val occupied = rows.map { it.command }.toSet()
        assertFalse(9 in occupied)
        val firstFree = (1..24).first { it != 8 && it !in occupied && it != 9 }
        val next = HomeSceneRegistry.freeCommand(rows, setOf(firstFree), setOf(9))
        assertNotEquals(firstFree, next)
        assertNotEquals(9, next)
        assertNull(HomeSceneRegistry.freeCommand(rows, (1..24).toSet(), setOf(9)))
    }
}
