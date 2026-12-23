package dev.fit3.home

/**
 * The last call notification (WhatsApp or the phone app) seen while a caller-name switch is on, for Settings > Caller name on calls: what was read from it, or
 * why it was not taken as an incoming call. Held in memory only; never logged or stored. Android-free.
 */
class CallCapture {
    enum class Source { PERSON, TITLE, PEOPLE, CONTACTS, NONE }
    /** [name] is null when the call had no usable name. [incoming] false: [callType], [category] and [fullScreen] say why. */
    data class Seen(val atMs: Long, val incoming: Boolean, val name: String?, val source: Source, val callType: Int?, val category: String?, val fullScreen: Boolean, val phone: Boolean = false)

    @Volatile var last: Seen? = null; private set
    private var key: String? = null

    /** Message notifications are not recorded. A repost of the same call keeps the time it was first seen. */
    @Synchronized fun seen(i: WhatsAppCallSelection.Input, nowMs: Long) {
        if (i.callType == null && i.category != "call") return
        val incoming = WhatsAppCallSelection.isIncoming(i)
        val before = last
        // Answering turns the notification into an ongoing one: that must not hide what the ringing one gave. The other kind of call is another call.
        if (!incoming && before != null && before.incoming && before.phone == i.phone && nowMs - before.atMs < KEEP_MS) return
        val source = if (!incoming) Source.NONE else
            Source.values().getOrElse(WhatsAppCallSelection.names(i).indexOfFirst { it != null }) { Source.NONE }
        val at = if (before != null && before.incoming == incoming && key == i.key) before.atMs else nowMs
        key = i.key
        last = Seen(at, incoming, if (incoming) WhatsAppCallSelection.callerName(i) else null, source, i.callType, i.category, i.hasFullScreenIntent, i.phone)
    }

    /** The notification is gone: the next one with this key is another call. */
    @Synchronized fun ended(key: String) { if (this.key == key) this.key = null }

    companion object {
        const val KEEP_MS = 10 * 60_000L
        val shared = CallCapture()
    }
}
