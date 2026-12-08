package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class TodoFileTest {
    // Same bytes as watch/tests/todo_test.c, produced by an independent Python implementation of docs/todo-sync.md.
    private val goldenDat = "54444f3104030201020004000000000007436f6d707261730300054c65697465010d50c3a36f20696e74656772616c0005436166c3a904576f726b01000b53656e64207265706f72748cb386a5"
    private val goldenSav = "54444d31040302010400000001032556b71a"
    private fun hex(s: String) = ByteArray(s.length / 2) { s.substring(it * 2, it * 2 + 2).toInt(16).toByte() }
    private val lists = listOf(
        TodoList("Compras", listOf(false to "Leite", true to "Pão integral", false to "Café")),
        TodoList("Work", listOf(false to "Send report")))

    @Test fun encodesTheGoldenSnapshot() {
        assertArrayEquals(hex(goldenDat), TodoFile.encode(0x01020304L, lists))
    }

    @Test fun extendedSnapshotIncludesTrueTotals() {
        // Independent Python-packed TDO2 fixture, also used by watch/tests/todo_test.c.
        val golden = "54444f3204030201010002000000000004576f726b021e000400000141010142b03b747e"
        val list = TodoList("Work", listOf(false to "A", true to "B"), openTotal = 30, doneTotal = 4)
        assertArrayEquals(hex(golden), TodoFile.encode(0x01020304L, listOf(list)))
        assertThrows(IllegalArgumentException::class.java) { TodoFile.encode(1, listOf(list.copy(openTotal = 0))) }
        assertThrows(IllegalArgumentException::class.java) { TodoFile.encode(1, listOf(list.copy(doneTotal = null))) }
        val fitted = TodoFile.forBand(listOf(list)).single()
        assertEquals(30, fitted.openTotal); assertEquals(4, fitted.doneTotal)
    }

    @Test fun decodesTheGoldenMarks() {
        val done = lists.flatMap { l -> l.items.map { it.first } }
        val marks = TodoFile.decodeMarks(hex(goldenSav), 0x01020304L, done)!!
        assertEquals(mapOf(0 to true, 1 to false), marks.changes)   // Leite done on the band, Pão integral reopened
    }

    @Test fun rejectsMarksThatDoNotBelong() {
        val done = listOf(false, true, false, false)
        val good = hex(goldenSav)
        assertNull(TodoFile.decodeMarks(good, 0x01020305L, done))                       // another snapshot
        assertNull(TodoFile.decodeMarks(good, 0x01020304L, done + false))               // item count differs
        assertNull(TodoFile.decodeMarks(good, 0x01020304L, listOf(true, true, false, false))) // contradicts the snapshot
        assertNull(TodoFile.decodeMarks(good.copyOf(good.size - 1), 0x01020304L, done))
        for (i in good.indices) assertNull("flip $i", TodoFile.decodeMarks(good.copyOf().also { it[i] = (it[i].toInt() xor 0x40).toByte() }, 0x01020304L, done))
    }

    @Test fun enforcesTheBandsLimits() {
        assertThrows(IllegalArgumentException::class.java) { TodoFile.encode(1, List(9) { TodoList("l$it", emptyList()) }) }
        assertThrows(IllegalArgumentException::class.java) { TodoFile.encode(1, listOf(TodoList("x", List(201) { false to "a" }))) }
        assertThrows(IllegalArgumentException::class.java) { TodoFile.encode(1, listOf(TodoList("x", listOf(false to "a".repeat(161))))) }
        assertThrows(IllegalArgumentException::class.java) { TodoFile.encode(1, listOf(TodoList("", emptyList()))) }
        assertThrows(IllegalArgumentException::class.java) { TodoFile.encode(1, listOf(TodoList("x", listOf(false to "a\nb")))) }
        assertThrows(IllegalArgumentException::class.java) { TodoFile.encode(1, List(4) { l -> TodoList("l$l", List(200) { false to "a" }) }) } // 800 > 600
        assertEquals(160, TodoFile.encode(1, listOf(TodoList("x", listOf(false to "a".repeat(160))))).let { it[16 + 1 + 1 + 1 + 1].toInt() and 0xFF })
    }

    @Test fun fitCutsOnCharacterBoundaries() {
        assertEquals("é".repeat(20), TodoFile.fit("é".repeat(30), 40))
        assertEquals("a", TodoFile.fit("a\n", 40))
        assertEquals("-", TodoFile.fit("\n\t", 40))
        assertEquals("😀".repeat(10), TodoFile.fit("😀".repeat(12), 40))
        TodoFile.encode(1, listOf(TodoList(TodoFile.fit("ç".repeat(50), TodoFile.NAME_MAX), listOf(false to TodoFile.fit("ã".repeat(50), TodoFile.TEXT_MAX)))))
    }

    @Test fun foldKeepsLettersAndDropsAccents() {
        assertEquals("Pao integral, Cafe, louca, Joao", TodoFile.fold("Pão integral, Café, louça, João"))
        assertEquals("a? b", TodoFile.fold("a😀 b").replace("??", "?"))   // a surrogate pair folds to two characters
        assertEquals("a b", TodoFile.fold("a\tb"))
    }
    @Test fun forBandFoldsAndFits() {
        val out = TodoFile.forBand(listOf(TodoList("Compras", listOf(true to "Pão integral", false to "ç".repeat(60))), TodoList("João", emptyList())))
        assertEquals("Pao integral", out[0].items[0].second)
        assertEquals("c".repeat(60), out[0].items[1].second)   // whole: under TEXT_MAX
        assertEquals("d".repeat(160), TodoFile.forBand(listOf(TodoList("x", listOf(false to "d".repeat(200))))).single().items.single().second)
        assertEquals("Joao", out[1].name)
        TodoFile.encode(1, out)   // fits the format
        assertEquals(600, TodoFile.forBand(List(4) { TodoList("l$it", List(300) { false to "a" }) }).sumOf { it.items.size })
        assertEquals(200, TodoFile.forBand(listOf(TodoList("big", List(300) { false to "a" }))).single().items.size)
    }
    @Test fun forBandKeepsEveryTextWholeEvenAtTheMaximum() {
        val full = TodoFile.forBand(List(3) { l -> TodoList("list $l", List(200) { "x".repeat(160) }.map { false to it }) })   // 600 x 160 B
        assertEquals(600, full.sumOf { it.items.size })
        assertTrue(full.all { l -> l.items.all { it.second.length == 160 } })
        val bytes = TodoFile.encode(1, full)
        assertTrue("file ${bytes.size}", bytes.size in 65536..TodoFile.MAX_FILE)   // past 16-bit offsets, under the limit
        // the first 40 bytes are the row preview, the rest the item screen: both stay in the same text
        assertEquals("short", TodoFile.forBand(listOf(TodoList("a", listOf(false to "short")))).single().items.single().second)
    }
}
