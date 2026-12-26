package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class ProtocolTest {
    @Test fun sceneAcceptanceNeverMeansVerifiedState() {
        val trigger = Command(Protocol.TRIGGER, 1, 0, 1)
        assertArrayEquals(byteArrayOf(1,3,1,0,1,0), Protocol.encode(trigger))
        assertArrayEquals(byteArrayOf(1,0x83.toByte(),1,255.toByte(),1,0,5,0), Protocol.encodeReply(Reply(trigger,255,5)))
        assertThrows(IllegalArgumentException::class.java) { Protocol.encode(trigger.copy(value=1)) }
        assertThrows(IllegalArgumentException::class.java) { Protocol.encodeReply(Reply(trigger,1,0)) }
        assertThrows(IllegalArgumentException::class.java) { Protocol.encodeReply(Reply(trigger,1,5)) }
        assertThrows(IllegalArgumentException::class.java) { Protocol.encodeReply(Reply(Command(1,1,1,1),255,5)) }
    }

    @Test fun controlsAndExactNotificationAllowlist() {
        for (id in 1..24) {
            val c = Command(Protocol.TRIGGER, id, 0, 1)
            assertEquals(c, Protocol.decode(Protocol.encode(c)))
            assertEquals(c, Notifications.parse(Settings.commandLabels[id - 1], 1))
        }
        listOf("1 RUN", "7 RUN", "kitchen", "KITCHEN ", "BED2", "", "ON").forEach { assertNull(Notifications.parse(it, 1)) }
        assertNull(Notifications.parse("C", 9))
    }

    @Test fun titleOnlyNoticesKeepTheStatusFileProtocol() {
        assertEquals("", Notifications.TEXT)
        assertEquals("", GpsNotice.TEXT)
        val notice = java.io.File("../../watch/notice.h").takeIf { it.exists() } ?: java.io.File("../watch/notice.h")
        assertTrue(notice.readText().contains("#define NT_LINK_TITLE \"${Notifications.TITLE}\""))
        assertTrue(notice.readText().contains("#define NT_GPS_TITLE \"${GpsNotice.TITLE}\""))
    }

    @Test fun statusFileKeepsOneEntryPerDevice() {
        var t = ByteArray(48)
        t = BandResult.record(t, 2, Protocol.ACCEPTED)
        assertEquals(listOf(0, 0, 1, 5), t.take(4).map { it.toInt() and 0xFF })
        t = BandResult.record(t, 1, 3); t = BandResult.record(t, 2, 3)
        assertEquals(listOf(1, 3, 2, 3), t.take(4).map { it.toInt() and 0xFF })
        repeat(300) { t = BandResult.record(t, 8, 5) }
        t = BandResult.record(t, 24, 3)
        assertEquals(listOf(1, 3), t.takeLast(2).map { it.toInt() and 0xFF })
        assertTrue((t[14].toInt() and 0xFF) in 1..255)       // never 0 after wrapping
        val notice = java.io.File("../../watch/notice.h").takeIf { it.exists() } ?: java.io.File("../watch/notice.h")
        assertTrue(java.io.File(notice.parentFile, "control.h").readText().contains("#define HC_PHONE ${Protocol.PHONE}u"))
        assertTrue(notice.readText().contains("#define NT_RESULT_PATH \"${BandResult.PATH}\""))
    }

    @Test fun dismissedNotificationRestoresAtMostFiveTimesAMinute() {
        var history = emptyList<Long>()
        for (i in 0 until Notifications.RESTORE_LIMIT) {
            val (ok, kept) = Notifications.allowRestore(history, 1_000L + i); assertTrue(ok); history = kept
        }
        val (blocked, kept) = Notifications.allowRestore(history, 2_000L)
        assertFalse(blocked); assertEquals(Notifications.RESTORE_LIMIT, kept.size)
        val (again, after) = Notifications.allowRestore(kept, 1_000L + Notifications.RESTORE_WINDOW_MS)
        assertTrue(again); assertEquals(listOf(1_001L, 1_002L, 1_003L, 1_004L, 61_000L), after)
        // A clock that went backwards (reboot) drops the old entries instead of blocking forever.
        assertTrue(Notifications.allowRestore(listOf(90_000L, 90_001L, 90_002L, 90_003L, 90_004L), 10L).first)
    }

    @Test fun littleEndianAndMalformedFrames() {
        val command = Command(1, 5, 1, 0x1234)
        assertArrayEquals(byteArrayOf(1,1,5,1,0x34,0x12), Protocol.encode(command))
        assertEquals(command, Protocol.decode(Protocol.encode(command)))
        listOf(byteArrayOf(), byteArrayOf(1,1,1,1,0,0), byteArrayOf(1,2,1,1,1,0), byteArrayOf(1,1,9,1,1,0), byteArrayOf(1,1,8,1,1,0), byteArrayOf(2,1,1,1,1,0)).forEach { bytes ->
            assertThrows(IllegalArgumentException::class.java) { Protocol.decode(bytes) }
        }
        assertArrayEquals(byteArrayOf(1,0x81.toByte(),5,1,0x34,0x12,0,0), Protocol.encodeReply(Reply(command,1,0)))
    }
    @Test fun evictedRequestsAndRolloverFailClosed() {
        var writes = 0
        val processor = CommandProcessor { writes++; Reply(it, it.value, 0) }
        (1..130).forEach { processor.handle(Command(1, 1, 1, it)) }
        assertThrows(IllegalArgumentException::class.java) { processor.handle(Command(1, 1, 1, 1)) }
        assertEquals(130, writes)
        processor.handle(Command(1, 1, 1, 65535))
        assertThrows(IllegalArgumentException::class.java) { processor.handle(Command(1, 1, 1, 1)) }
        assertEquals(131, writes)
    }
    @Test fun duplicateDoesNotWriteAgainAndConflictRejected() {
        var writes = 0
        val processor = CommandProcessor { writes++; Reply(it, it.value, 0) }
        val command = Command(1,1,1,1)
        assertEquals(processor.handle(command), processor.handle(command))
        assertEquals(1,writes)
        assertThrows(IllegalArgumentException::class.java) { processor.handle(command.copy(value=0)) }
    }
}
