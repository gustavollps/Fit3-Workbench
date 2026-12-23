package dev.fit3.home

import android.content.Context
import android.os.PowerManager
import android.os.SystemClock

/**
 * "Show caller name on the band": sends the name of a ringing WhatsApp or phone call to the band's call screen over the file service
 * ([CallName.path], [BandFiles.sendCallName]). Off by default. Runs on one worker thread in the process the system keeps bound for the
 * notification listener ([WhatsAppPhotos]); no service of its own. The name stays in memory: it is never logged or stored.
 */
object CallNameLink {
    const val WHO = "Caller name"
    private const val PREFS = "band"
    private const val ENABLED = "wa_call_band"
    /** How long one attempt waits for a link held by an operation that does not take short jobs. */
    private const val LOCK_WAIT_MS = 4_000L
    /** Shorter than [BandLink.RETRY_PAUSE_MS]: the call may be over in seconds, and a failed attempt is repeated anyway while it rings. */
    private const val CONNECT_PAUSE_MS = 1_000L
    private const val SESSION_MS = 15_000L
    private const val LOG = "CallName"

    enum class Result { DELIVERED, BUSY, NOT_CONNECTED }
    /** The last attempt to send a name (never the name itself), for Settings. */
    data class Attempt(val atMs: Long, val result: Result)
    @Volatile var last: Attempt? = null; private set

    private val state = CallNameState()
    private val lock = Object()
    private var worker: Thread? = null

    fun enabled(context: Context) = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(ENABLED, false)

    fun setEnabled(context: Context, on: Boolean) {
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(ENABLED, on).apply()
        if (!on) onDisconnected(context)
    }

    /** A notification of WhatsApp or the phone app was posted or updated; [call] is null when it is not an incoming call. */
    fun onSource(context: Context, key: String, call: WhatsAppCallSelection.Input?) {
        if (!enabled(context)) return
        if (call == null) state.end(key) else state.ring(key, WhatsAppCallSelection.callerName(call), SystemClock.elapsedRealtime(), call.phone)
        kick(context)
    }

    fun onRemoved(context: Context, key: String) { state.end(key); kick(context) }
    fun onDisconnected(context: Context) { state.endAll(); kick(context) }

    /** Wakes the worker, or starts it when there is something to do. Never blocks on the band. */
    private fun kick(context: Context) = synchronized(lock) {
        lock.notifyAll()
        if (worker != null || state.step(SystemClock.elapsedRealtime()) == CallNameState.Step.Idle) return@synchronized
        val app = context.applicationContext
        worker = Thread({ work(app) }, "call-name").apply { isDaemon = true; start() }
    }

    private fun work(context: Context) {
        // The phone is usually awake while it rings; this keeps the retry pauses honest if it is not.
        val wake = runCatching {
            context.getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "fit3:call-name")
                .apply { setReferenceCounted(false); acquire(CallNameState.RING_TTL_MS + CallNameState.LIMIT_MS) }
        }.getOrNull()
        try {
            while (true) {
                synchronized(lock) {
                    val step = state.step(SystemClock.elapsedRealtime())
                    if (step == CallNameState.Step.Idle) { worker = null; return }
                    if (step is CallNameState.Step.Sleep) { lock.wait(step.ms.coerceAtLeast(1)); null } else step
                } ?: continue
                attempt(context)
            }
        } finally {
            synchronized(lock) { if (worker === Thread.currentThread()) worker = null }
            runCatching { wake?.release() }
        }
    }

    private fun attempt(context: Context) {
        val goal = state.current(SystemClock.elapsedRealtime()) ?: return
        var written: CallNameState.Op? = null
        try {
            // viaHolder: a holder that takes short jobs (GPS feed, photo warm link, data check) sends it in its own session.
            BandLink.use(context, SESSION_MS, LOCK_WAIT_MS, who = WHO, viaHolder = true, key = "call-name", retryPauseMs = CONNECT_PAUSE_MS,
                cancelled = { !state.wanted(SystemClock.elapsedRealtime()) }) { files ->
                val op = state.begin(SystemClock.elapsedRealtime()) ?: return@use
                written = op
                files.sendCallName(CallName.path(op.name, op.phone))
                state.delivered(op)
                if (!op.clear) last = Attempt(System.currentTimeMillis(), Result.DELIVERED)
            }
        } catch (e: Exception) {
            if (e is InterruptedException && !state.wanted(SystemClock.elapsedRealtime())) return     // the call ended first
            val op = written ?: goal
            state.failed(op, SystemClock.elapsedRealtime())
            val result = if ((e as? LinkException)?.kind == SyncError.BAND_BUSY) Result.BUSY else Result.NOT_CONNECTED
            if (!op.clear) last = Attempt(System.currentTimeMillis(), result)
            // The class only: nothing from an exception's text reaches the log.
            android.util.Log.w(LOG, "${if (op.clear) "clear" else "send"} failed: $result (${e.javaClass.simpleName})")
        }
    }
}
