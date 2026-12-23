package dev.fit3.home

/**
 * Android-free parts of [CallNameLink]: the file-service path that carries a caller's name to the band
 * (contract: docs/band-data-paths.md) and the decisions about when to send and clear it.
 */
object CallName {
    /** Reading this path alone clears the name on the band. */
    const val PREFIX = "/user/cn/"
    /** The same for a call of the phone app: the band shows it only on a call that has a number. */
    const val PHONE_PREFIX = "/user/cp/"
    /** What logs may show instead of a path: only the kind of call, the rest of a path is the name. */
    fun redacted(path: String) = (if (path.startsWith(PHONE_PREFIX)) PHONE_PREFIX else PREFIX) + "…"

    /** [PREFIX] + unpadded base64url of at most [WhatsAppCallSelection.NAME_MAX_BYTES] of the name's UTF-8; an empty or null name clears. */
    fun path(name: String?, phone: Boolean = false): String {
        val bytes = WhatsAppCallSelection.cap(name.orEmpty()).toByteArray(Charsets.UTF_8)
        return (if (phone && bytes.isNotEmpty()) PHONE_PREFIX else PREFIX) + java.util.Base64.getUrlEncoder().withoutPadding().encodeToString(bytes)
    }
}

/**
 * What the band should be told now, for one worker that sends one request at a time. Times are any monotonic milliseconds.
 * The latest ringing call wins. A name is sent once per call and name; a failed attempt is retried with [BACKOFF_MS] while the call
 * rings, at most [LIMIT_MS]. A clear follows when the band may hold a name that no ringing call wants. The request is always
 * picked when it is about to be written ([begin]), so a clear that waited cannot erase a newer call's name. Held in memory only.
 */
class CallNameState {
    /** [name] is empty for a clear. */
    data class Op(val call: Long, val name: String, val phone: Boolean = false) { val clear: Boolean get() = name.isEmpty() }

    sealed class Step {
        /** Nothing to do until another call event: the worker can end. */
        object Idle : Step()
        data class Sleep(val ms: Long) : Step()
        object Attempt : Step()
    }

    private class Call(val serial: Long, var name: String, var seenMs: Long, val phone: Boolean) { var delivered: String? = null }

    private val calls = LinkedHashMap<String, Call>()
    private var serial = 0L
    /** A name was delivered, or a request with one was written and not answered. */
    private var onBand = false
    private var tracked: Op? = null
    private var failures = 0
    private var notBeforeMs = 0L
    private var deadlineMs = 0L
    private var abandoned = false

    /** The call of [key] is ringing. A null name keeps what an earlier update of this call gave. */
    @Synchronized fun ring(key: String, name: String?, nowMs: Long, phone: Boolean = false) {
        val call = calls.getOrPut(key) { Call(++serial, "", nowMs, phone) }
        call.seenMs = nowMs
        if (name != null) call.name = name
    }

    /** The call notification of [key] was removed, or no longer describes an incoming call. */
    @Synchronized fun end(key: String) { calls.remove(key) }
    @Synchronized fun endAll() = calls.clear()

    private fun goal(): Op? {
        val call = calls.values.lastOrNull()
        if (call != null && call.name.isNotEmpty()) return if (call.delivered == call.name) null else Op(call.serial, call.name, call.phone)
        return if (onBand) Op(0, "") else null
    }

    /** The current goal with its retry budget, or null when there is none or it ran out of time. */
    private fun pending(nowMs: Long): Op? {
        calls.values.removeAll { nowMs - it.seenMs >= RING_TTL_MS }          // the removal was never seen
        val goal = goal()
        if (goal != tracked) { tracked = goal; failures = 0; notBeforeMs = nowMs; deadlineMs = nowMs + LIMIT_MS; abandoned = false }
        if (goal != null && !abandoned && nowMs >= deadlineMs) {
            abandoned = true
            if (goal.clear) { onBand = false; return pending(nowMs) }        // give up on the clear for good
        }
        return if (abandoned) null else goal
    }

    @Synchronized fun step(nowMs: Long): Step {
        val goal = pending(nowMs)
        val expiry = calls.values.minOfOrNull { it.seenMs + RING_TTL_MS - nowMs }
        if (goal == null) return if (expiry == null) Step.Idle else Step.Sleep(expiry)
        if (nowMs >= notBeforeMs) return Step.Attempt
        return Step.Sleep(minOf(notBeforeMs - nowMs, deadlineMs - nowMs, expiry ?: Long.MAX_VALUE))
    }

    /** True while a session is still worth opening. */
    @Synchronized fun wanted(nowMs: Long): Boolean = pending(nowMs) != null
    /** The goal to charge a failure to when no request was written. */
    @Synchronized fun current(nowMs: Long): Op? = pending(nowMs)

    /** The request to write now, or null when there is nothing left to say. From here on a name counts as possibly on the band. */
    @Synchronized fun begin(nowMs: Long): Op? = pending(nowMs)?.also { if (!it.clear) onBand = true }

    /** The band answered [op]. */
    @Synchronized fun delivered(op: Op) {
        if (op.clear) onBand = false
        else { onBand = true; calls.values.firstOrNull { it.serial == op.call }?.delivered = op.name }
    }

    @Synchronized fun failed(op: Op, nowMs: Long) {
        if (op != tracked) return
        notBeforeMs = nowMs + BACKOFF_MS[minOf(failures, BACKOFF_MS.size - 1)]
        failures++
    }

    companion object {
        val BACKOFF_MS = longArrayOf(1_000, 2_000, 4_000)
        const val LIMIT_MS = 45_000L
        /** A call that was not updated for this long counts as ended. */
        const val RING_TTL_MS = 90_000L
    }
}
