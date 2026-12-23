package dev.fit3.home

/**
 * Short result texts for the Music tab's toasts. A text names what happened and, only when the user can do something about it from the
 * companion or the band, what to do. Slot numbers, timings and exception details go to the log, never here. Pure.
 */
object MusicMessages {
    /** A failure whose message is already short and user-facing (written for a toast). */
    open class UserError(message: String) : BandFiles.BandException(message)

    const val INDEX_TIMEOUT = "The band did not answer. Open Music on the band once, then try again."
    /** The band's Music app is an older build than this companion's: it cannot publish the index, so opening it again does not help. */
    const val INDEX_OUTDATED = "The Music app on the band is out of date. Update it in the Band apps tab, then open Music on the band once."
    /** Failures fixed on the band itself (open or update its Music app); the companion shows them with a Try again button. */
    val BAND_APP_HINTS = setOf(INDEX_TIMEOUT, INDEX_OUTDATED, NO_STORAGE_READING)
    /** A write into the Music data folder found it missing (BandFiles.AppDataFolderMissing): a band that has never run this Music build. Nothing was sent; the send toast carries it. */
    const val FOLDER_MISSING = "The band has no Music folder yet. Open Music on the band once so it can create it, then send again."
    const val NO_SLOTS = "No free song slots on the band. Remove songs to free slots."
    const val NO_SPACE = "Not enough space on the band. Remove songs to free space (the Storage tab shows what is left)."
    const val NO_STORAGE_READING = "Open Music or the Storage manager on the band once, then try again (Storage tab)."
    /** The band's answer to opening its storage file is its generic file error even after [SPACE_TRIES] fresh sessions: it is not serving files right now (seen just after the position feed's long session) or the file does not exist yet: the band's generic file error does not tell which. */
    const val STORAGE_FILE_REFUSED = "The band did not open its storage file. Open Music on the band once; if the GPS link is on, turn it off and wait a few seconds. Then try again."
    const val SPACE_TRIES = 4
    const val SPACE_RETRY_MS = 4_000L
    const val CHANGED ="Songs on the band changed. Check the selection and try again."
    /** Before the one automatic new read after a send found a slot not as listed; the send then continues. */
    const val RECHECK = "Songs on the band changed. Checking the band again…"
    /** The popup while the band answers no hash request (MusicHashVerify.NoAnswer); the check goes on by itself once Music runs on the band. */
    const val NO_ANSWER_TITLE = "Band not answering"
    const val NO_ANSWER = "The band has not answered the song check. Its Music app has probably not run since the band restarted.\n\n" +
        "Open Music on the band: the check then continues by itself and this message closes.\n\n" +
        "Or read every song back from the band instead, which is slow."
    const val NO_ANSWER_WAIT = "Keep waiting"
    const val NO_ANSWER_READ_BACK = "Read back now"
    const val GENERIC = "Could not finish. Try again."

    private fun songs(n: Int) = if (n == 1) "1 song" else "$n songs"

    /** The toast for a failure. */
    fun failure(e: Throwable): String = when (e) {
        is java.util.concurrent.CancellationException -> "Stopped."
        is LinkException -> when (e.kind) {
            SyncError.BAND_BUSY -> "The band is busy. Try again shortly."
            SyncError.BLUETOOTH_OFF -> "Turn on Bluetooth, then try again."
            SyncError.PERMISSION -> "Allow Nearby devices for this app, then try again."
            SyncError.BAND_UNREACHABLE -> "Cannot reach the band. Check that it is connected to the phone."
            SyncError.TIMEOUT -> "The band did not answer. Try again."
            else -> GENERIC
        }
        is MusicBand.ListingChanged -> CHANGED
        is UserError -> e.message ?: GENERIC
        is BandFiles.AppDataFolderMissing -> FOLDER_MISSING
        is BandFiles.WriteNotStarted -> if (e.message?.startsWith("Not enough space") == true) NO_SPACE else GENERIC
        else -> GENERIC
    }

    /** The toast after a send queue. [sent]: verified songs; [skipped]: songs the band already held or repeated in the queue; [failure]: why it stopped early. */
    fun sendResult(sent: Int, queued: Int, skipped: Int, stopped: Boolean, failure: Throwable? = null): String {
        val already = if (skipped > 0) " ${songs(skipped)} already on the band." else ""
        return when {
            failure != null && failure !is java.util.concurrent.CancellationException ->
                (if (sent > 0) "Sent $sent of ${songs(queued)}. " else "") + failure(failure) + already
            stopped || failure != null -> "Stopped. Sent $sent of ${songs(queued)}." + already
            queued == 0 -> if (skipped == 1) "Already on the band." else "All ${songs(skipped)} are already on the band."
            else -> "Sent ${songs(sent)}." + already
        }
    }

    /** The toast after removing songs from the band. */
    fun removeResult(removed: Int, selected: Int, failure: Throwable? = null): String =
        if (failure == null) "Removed ${songs(removed)} from the band."
        else (if (removed > 0) "Removed $removed of ${songs(selected)}. " else "") + failure(failure)
}
