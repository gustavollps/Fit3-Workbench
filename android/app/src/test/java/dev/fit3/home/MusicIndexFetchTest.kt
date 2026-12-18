package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class MusicIndexFetchTest {
    private val music = BandApps.Entry(MusicIndexFetch.MUSIC_FILE, "Music", 10, "a".repeat(64), BandApps.Kind.APP)
    private val index = BandApps.Index(listOf(music))
    private fun table(slot: BandInstall.Slot?) = List(BandInstall.SLOTS) { if (it == 3) slot else null }

    @Test fun anOlderMusicBuildOnTheBandIsOutdated() {
        assertTrue(MusicIndexFetch.outdated(index, table(BandInstall.Slot("Music", 10, "b".repeat(64)))))
    }

    @Test fun currentAbsentOrUnreadMusicIsNotReportedOutdated() {
        assertFalse(MusicIndexFetch.outdated(index, table(BandInstall.Slot("Music", 10, "a".repeat(64)))))
        assertFalse(MusicIndexFetch.outdated(index, table(null)))
        assertFalse(MusicIndexFetch.outdated(index, null))
        assertFalse(MusicIndexFetch.outdated(BandApps.Index(emptyList()), table(BandInstall.Slot("Music", 10, "b".repeat(64)))))
    }

    @Test fun theOutdatedTextTellsTheUserToUpdateTheBandApp() {
        assertTrue(MusicMessages.INDEX_OUTDATED.contains("Update"))
        assertEquals(MusicMessages.INDEX_OUTDATED, MusicMessages.failure(MusicMessages.UserError(MusicMessages.INDEX_OUTDATED)))
    }
}
