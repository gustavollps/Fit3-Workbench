package dev.fit3.home

/** Which active ntfy notification a band request means. Pure, so it runs in plain JVM tests. */
object NtfySelection {
    const val PACKAGE = "io.heckel.ntfy"
    /** The band's raw notice time and the notification's `when` (ntfy: its message time, whole seconds) must agree within this. */
    const val TIME_SLACK_MS = 2_000L

    class Candidate<T>(val whenMs: Long, val title: String?, val text: String?, val picture: T)

    /**
     * The one picture the band means: a notification whose time is within [TIME_SLACK_MS] of [timeMs], preferring the one whose title and text hashes also match.
     * Several equally good candidates, or a time that matches none, resolve to nothing (the hashes alone are never enough: topic titles repeat).
     */
    fun <T> resolve(items: Sequence<Candidate<T>>, timeMs: Long, titleHash: Long?, textHash: Long?): T? {
        if (timeMs <= 0) return null
        val exact = items.filter { it.whenMs == timeMs }.toList()      // the band's list carries the notification's own time
        if (exact.size == 1) return exact[0].picture
        val near = items.filter { Math.abs(it.whenMs - timeMs) < TIME_SLACK_MS }.toList()
        fun th(c: Candidate<T>) = c.title?.let { WhatsAppPhotoSelection.fingerprint(it) }
        fun xh(c: Candidate<T>) = c.text?.let { WhatsAppPhotoSelection.textFingerprint(it) }
        val both = near.filter { th(it) == titleHash && xh(it) == textHash }
        if (both.size == 1) return both[0].picture
        val one = near.filter { th(it) == titleHash || xh(it) == textHash }
        if (one.size == 1) return one[0].picture
        return near.singleOrNull()?.picture
    }
}
