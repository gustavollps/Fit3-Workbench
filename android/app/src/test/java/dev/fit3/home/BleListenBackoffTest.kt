package dev.fit3.home

import org.junit.Assert.assertEquals
import org.junit.Test

class BleListenBackoffTest {
    @Test fun schedule() {
        assertEquals(listOf(2_000L, 5_000L, 15_000L, 30_000L, 30_000L), (0..4).map { BleListenBackoff.delayMs(it) })
    }
}
