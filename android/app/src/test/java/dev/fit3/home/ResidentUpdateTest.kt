package dev.fit3.home

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ResidentUpdateTest {
    @Test fun onlyUpdatesOrReinstallsOfResidentAppsNeedReminder() {
        for ((file, name) in listOf("music_app.f3x" to "Music", "sets_timer.f3x" to "Sets timer", "map_app.f3x" to "Map")) {
            assertTrue(ResidentUpdate.needsRestart(file, name, name))
            assertFalse(ResidentUpdate.needsRestart(file, name, null))
            assertFalse(ResidentUpdate.needsRestart(file, name, "Another app"))
        }
        assertFalse(ResidentUpdate.needsRestart("photo_app.f3x", "Photo", "Photo"))
        assertFalse(ResidentUpdate.needsRestart(null, "Music", "Music"))
        assertFalse(ResidentUpdate.needsRestart("music_app.f3x", null, null))
    }
}
