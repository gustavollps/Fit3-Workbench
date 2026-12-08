package dev.fit3.home

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class MusicImportJobTest {
    @Test fun overallCountsFinishedFilesPlusCurrent() {
        assertEquals(0, MusicImportJob.overall(0, 4, 0))
        assertEquals(12, MusicImportJob.overall(0, 4, 50))
        assertEquals(50, MusicImportJob.overall(2, 4, 0))
        assertEquals(100, MusicImportJob.overall(3, 4, 100))
        assertEquals(0, MusicImportJob.overall(0, 0, 50))
    }
    @Test fun updateNotifiesOnceForSameStateAndFinishClears() {
        var calls = 0; val l = { calls++; Unit }; MusicImportJob.listeners.add(l)
        try {
            MusicImportJob.update(3, 1, "a.mp3", 40); MusicImportJob.update(3, 1, "a.mp3", 40)
            assertEquals(1, calls); assertEquals(46, MusicImportJob.state!!.percent)
            MusicImportJob.finish(); assertNull(MusicImportJob.state); assertTrue(calls == 2)
        } finally { MusicImportJob.listeners.remove(l) }
    }
    @Test fun mp3Detection() {
        assertTrue(MusicFolder.isMp3("Song.MP3", null)); assertTrue(MusicFolder.isMp3("x", "audio/mpeg")); assertTrue(!MusicFolder.isMp3("a.flac", "audio/flac"))
    }
}
