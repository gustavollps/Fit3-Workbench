package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class MusicMessagesTest {
    @Test fun failuresAreShortAndNameOnlyWhatTheUserCanDo() {
        assertEquals("The band is busy. Try again shortly.", MusicMessages.failure(LinkException(SyncError.BAND_BUSY, "The band link is held by X (since 10:00)")))
        assertEquals("Turn on Bluetooth, then try again.", MusicMessages.failure(LinkException(SyncError.BLUETOOTH_OFF, "Bluetooth is off.")))
        assertEquals(MusicMessages.CHANGED, MusicMessages.failure(MusicBand.ListingChanged("Slot 7 no longer contains the exact cleared marker")))
        assertEquals(MusicMessages.INDEX_TIMEOUT, MusicMessages.failure(MusicMessages.UserError(MusicMessages.INDEX_TIMEOUT)))
        assertEquals(MusicMessages.NO_SPACE, MusicMessages.failure(BandFiles.WriteNotStarted("Not enough space: 1 MB free; need 3 MB including reserve.")))
        assertEquals(MusicMessages.FOLDER_MISSING, MusicMessages.failure(BandFiles.AppDataFolderMissing(MusicTransfer.DIR)))
        assertTrue(MusicMessages.sendResult(0, 2, 0, false, BandFiles.AppDataFolderMissing(MusicTransfer.DIR)).contains("Open Music on the band once"))
        assertEquals(MusicMessages.GENERIC, MusicMessages.failure(BandFiles.BandException("unexpected file read response 0x33 at slot 12")))
        assertEquals(MusicMessages.GENERIC, MusicMessages.failure(IllegalStateException("hashed 10 of 20 bytes")))
        assertEquals("Stopped.", MusicMessages.failure(java.util.concurrent.CancellationException()))
        for (kind in SyncError.values()) assertFalse(MusicMessages.failure(LinkException(kind, "detail 123")).contains("123"))
    }

    @Test fun sendResults() {
        assertEquals("Sent 2 songs.", MusicMessages.sendResult(2, 2, 0, false))
        assertEquals("Sent 1 song.", MusicMessages.sendResult(1, 1, 0, false))
        assertEquals("Sent 2 songs. 1 song already on the band.", MusicMessages.sendResult(2, 2, 1, false))
        assertEquals("Already on the band.", MusicMessages.sendResult(0, 0, 1, false))
        assertEquals("All 3 songs are already on the band.", MusicMessages.sendResult(0, 0, 3, false))
        assertEquals("Stopped. Sent 1 of 3 songs.", MusicMessages.sendResult(1, 3, 0, true))
        assertEquals("Sent 1 of 3 songs. " + MusicMessages.NO_SLOTS, MusicMessages.sendResult(1, 3, 0, false, MusicMessages.UserError(MusicMessages.NO_SLOTS)))
        assertEquals(MusicMessages.GENERIC, MusicMessages.sendResult(0, 3, 0, false, BandFiles.BandException("Broken pipe")))
    }

    @Test fun removeResults() {
        assertEquals("Removed 2 songs from the band.", MusicMessages.removeResult(2, 2))
        assertEquals("Removed 1 of 2 songs. The band is busy. Try again shortly.", MusicMessages.removeResult(1, 2, LinkException(SyncError.BAND_BUSY, "x")))
        assertEquals(MusicMessages.CHANGED, MusicMessages.removeResult(0, 2, MusicBand.ListingChanged("Slot 3 changed")))
    }
}
