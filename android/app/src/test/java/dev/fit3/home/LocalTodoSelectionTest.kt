package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class LocalTodoSelectionTest {
    @Test fun openItemsTakePriorityAcrossListsAndOrderAndTotalsRemainIntact() {
        fun list(name: String, done: List<Boolean>) = SourceList(name, done.indices.map { "$name-$it" }, done.indices.map { "task $it" }, done, done.count { !it }, done.count { it })
        val first = list("first", List(200) { true })
        val rest = (1..3).map { list("list$it", List(200) { false }) }
        val selected = selectForBand(listOf(first) + rest)
        assertTrue(selected[0].ids.isEmpty())
        assertEquals(200, selected[0].doneTotal)
        assertEquals(600, selected.sumOf { it.ids.size })
        assertEquals(rest.flatMap { it.ids }, selected.drop(1).flatMap { it.ids })
    }

    @Test fun capsAndMismatchedFieldsDoNotBreakParallelArrays() {
        val done = List(250) { it % 2 == 0 }
        val source = SourceList("one", (0 until 250).map { "$it" }, (0 until 240).map { "task $it" }, done, 125, 125)
        val result = selectForBand(List(10) { source })
        assertEquals(8, result.size)
        assertEquals(600, result.sumOf { it.ids.size })
        assertTrue(result.all { it.ids.size <= 200 && it.ids.size == it.texts.size && it.ids.size == it.done.size })
        assertTrue(result[0].ids.map { it.toInt() }.zipWithNext().all { (a, b) -> a < b })
    }
}
