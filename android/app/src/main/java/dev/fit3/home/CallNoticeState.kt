package dev.fit3.home

/**
 * Android-free post/cancel decisions for the one caller-name notice ([CallNotice]). Held in memory only: names are never stored.
 * One notice exists at a time; a call (source notification key) is posted once per name and never again after the user dismissed it.
 */
class CallNoticeState {
    sealed class Action {
        object None : Action()
        object Cancel : Action()
        data class Post(val name: String) : Action()
    }

    /** Name last posted for each call still ringing. */
    private val posted = HashMap<String, String>()
    private val dismissed = HashSet<String>()
    private var shown: String? = null

    /** The call of [key] is ringing. A null name never posts, and keeps what an earlier update of this call posted. */
    fun incoming(key: String, name: String?): Action {
        if (name == null || key in dismissed || posted[key] == name) return Action.None
        posted[key] = name
        shown = key
        return Action.Post(name)
    }

    /** The source notification was removed, or no longer describes an incoming call. */
    fun ended(key: String): Action {
        posted.remove(key)
        dismissed.remove(key)
        if (shown != key) return Action.None
        shown = null
        return Action.Cancel
    }

    /** The user dismissed our notice (phone or band). */
    fun dismissed() {
        shown?.let { dismissed.add(it) }
        shown = null
    }

    /** Listener lost or setting off. Dismissals are kept: the same call may still be ringing when the listener returns. */
    fun reset(): Action {
        posted.clear()
        val had = shown != null
        shown = null
        return if (had) Action.Cancel else Action.None
    }

    /** After a (re)connect: forget calls whose notification is gone, so a later call with the same key is not held back. */
    fun retain(activeKeys: Set<String>) {
        dismissed.retainAll(activeKeys)
        posted.keys.retainAll(activeKeys)
    }
}
