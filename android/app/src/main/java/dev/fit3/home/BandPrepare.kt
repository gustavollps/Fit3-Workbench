package dev.fit3.home

import java.util.concurrent.CopyOnWriteArrayList

/**
 * One steady status while the phone waits for the band (a requested Music index scan): the waits open a short band session every couple of seconds,
 * and the top bar and the progress notification would otherwise show each one appear and vanish. While [during] runs, they show [TEXT] instead of
 * the link holder when the link is free or held by one of those short polling sessions ([QUIET]); another holder is still shown by name.
 * The sessions are logged by [BandLink] as before. Listeners run on the calling thread.
 */
object BandPrepare {
    const val TEXT = "Preparing the band…"
    /** The [BandLink.use] labels of the polling sessions shown as [TEXT]. */
    val QUIET = setOf(MusicIndexFetch.WHO, MusicTransfer.REFRESH_WHO)
    private var depth = 0
    @Volatile var text: String? = null; private set
    val listeners = CopyOnWriteArrayList<() -> Unit>()
    private fun changed() = listeners.forEach { runCatching { it() } }

    fun <T> during(block: () -> T): T {
        synchronized(this) { depth++; text = TEXT }
        changed()
        try { return block() } finally {
            synchronized(this) { depth--; if (depth == 0) text = null }
            changed()
        }
    }

    /** The text to show instead of [holder], or null to show the holder (or nothing) as usual. */
    fun shownFor(holder: LinkHolder?): String? = text?.takeIf { holder == null || holder.label in QUIET }
}
