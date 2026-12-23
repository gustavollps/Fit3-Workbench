package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class CommandRunnerTest {
    private val sent = mutableListOf<Pair<Int, Int>>()

    @Test fun runsSceneAndReportsAccepted() {
        val fake = FakeTuya()
        val cmd = Notifications.parse(Settings.commandLabels[0], 1)!!
        val reply = CommandRunner.run(Settings(FakeTuya.config), cmd, fake.backend(), log = {}) { d, s -> sent += d to s }
        assertEquals(Protocol.ACCEPTED, reply.status)
        assertEquals(listOf(1 to Protocol.ACCEPTED), sent)
        assertEquals(1, fake.posts().size)
    }

    @Test fun cloudFailureIsReportedNotRetried() {
        val fake = FakeTuya().apply { throwOn = { java.io.IOException() } }
        val cmd = Notifications.parse(Settings.commandLabels[7], 1)!!
        val reply = CommandRunner.run(Settings(FakeTuya.config), cmd, fake.backend(), log = {}) { d, s -> sent += d to s }
        assertNotEquals(Protocol.ACCEPTED, reply.status)
        assertEquals(listOf(8 to reply.status), sent)
        assertTrue(fake.posts().size <= 1)
    }

    @Test fun deviceMapsLikeTheNotificationRoute() {
        // BLE device d (1..24) is the notification label commandLabels[d-1], so the same slot and scene key.
        for (d in 1..24) assertEquals(d, Notifications.parse(Settings.commandLabels[d - 1], 1)!!.device)
    }
}
