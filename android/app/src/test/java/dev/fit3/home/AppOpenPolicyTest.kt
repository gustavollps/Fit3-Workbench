package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class AppOpenPolicyTest {
    @Test fun skipsOnlyWhenSettingOnAndAppAlive() {
        assertFalse(AppOpenPolicy.shouldOpen(true, true))
        assertTrue(AppOpenPolicy.shouldOpen(true, false))     // app not running: open it as before
        assertTrue(AppOpenPolicy.shouldOpen(false, true))     // setting off: current behaviour
        assertTrue(AppOpenPolicy.shouldOpen(false, false))
    }
}
