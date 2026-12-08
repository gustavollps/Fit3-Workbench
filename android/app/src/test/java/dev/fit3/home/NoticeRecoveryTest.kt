package dev.fit3.home

import org.junit.Assert.assertEquals
import org.junit.Test

class NoticeRecoveryTest {
    @Test fun phoneSideHealthHonorsIntentAndPermission() {
        val h = NoticeRecovery::classify
        assertEquals(NoticeRecovery.Health.DISABLED, h(false, true, true, true))
        assertEquals(NoticeRecovery.Health.BLOCKED, h(true, false, true, false))
        assertEquals(NoticeRecovery.Health.BLOCKED, h(true, true, false, true))
        assertEquals(NoticeRecovery.Health.MISSING, h(true, true, true, false))
        assertEquals(NoticeRecovery.Health.ACTIVE, h(true, true, true, true))
    }

    @Test fun failedRunningRetryIsRescheduledByJobScheduler() {
        assertEquals(true, NoticeRecovery.rescheduleRunningJob(true, true))
        assertEquals(false, NoticeRecovery.rescheduleRunningJob(true, false))
        assertEquals(false, NoticeRecovery.rescheduleRunningJob(false, true))
    }

    @Test fun retryAfterDismissalBurstBecomesAvailableWithoutUnboundedReposting() {
        var history = emptyList<Long>()
        repeat(Notifications.RESTORE_LIMIT) {
            val (allowed, kept) = Notifications.allowRestore(history, 1000L + it)
            assertEquals(true, allowed)
            history = kept
        }
        assertEquals(false, Notifications.allowRestore(history, 2000L).first)
        assertEquals(true, Notifications.allowRestore(history, 1000L + Notifications.RESTORE_WINDOW_MS).first)
    }
}
