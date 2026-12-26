package dev.fit3.home

import android.content.Context

/** The status of a command, sent to the band over its file service instead of as a notification: the controls
 *  notification must stay untouched (the band replies to its seq_id). A 48-byte file, entry d-1 = {seq, status} for
 *  device d (1..24): each finished command bumps its device's seq (1..255, never 0, kept across restarts) and sets
 *  the status. The band remembers the seq it saw when it sent a command and takes the first different one, so
 *  several commands can be in flight and the file can be rewritten whole at any time (watch/notice.h).
 *  The session opens as soon as a command arrives ([received]), while the cloud call runs: the band gets the interim
 *  [Protocol.PHONE] if there is no outcome yet, then the outcome in the same session ([ResultRelay]).
 *  Best effort: when the band is busy or out of reach the band app times out. */
object BandResult {
    const val PATH = "/user/home_result.bin"
    private const val PREFS = "band-result"
    private const val SIZE = 48
    /** Pure: the table after device [device] finished with [status]. */
    fun record(table: ByteArray, device: Int, status: Int): ByteArray {
        require(device in 1..24 && (status in 1..5 || status == Protocol.PHONE) && table.size == SIZE)
        val out = table.copyOf(); val at = (device - 1) * 2
        val seq = (out[at].toInt() and 0xFF) % 255 + 1       // 1..255, wraps to 1
        out[at] = seq.toByte(); out[at + 1] = status.toByte()
        return out
    }
    @Synchronized private fun update(context: Context, device: Int, status: Int): ByteArray {
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val old = decode(prefs.getString("table", null))
        val next = record(old, device, status)
        prefs.edit().putString("table", next.joinToString("") { "%02x".format(it) }).commit()
        return next
    }
    private fun decode(value: String?): ByteArray {
        val raw = value?.chunked(2)?.mapNotNull { it.toIntOrNull(16)?.toByte() }?.toByteArray()
        return if (raw?.size == SIZE) raw else ByteArray(SIZE)
    }
    @Synchronized private fun current(context: Context): ByteArray =
        decode(context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString("table", null))
    private var app: Context? = null
    private val relay = ResultRelay({ device, status -> update(app!!, device, status) }, { current(app!!) })
    /** One writer thread, so the command job never waits for the band. Each write sends the newest table. */
    private val writer = java.util.concurrent.Executors.newSingleThreadExecutor { r -> Thread(r, "band-result").apply { isDaemon = true } }

    /** The phone has a command for [device]. The caller must end the receipt with [send] or [cancel]. */
    fun received(context: Context, device: Int): ResultRelay.Receipt {
        app = context.applicationContext
        return relay.received(device).also { flush() }
    }
    /** The outcome of a command; [receipt] is what [received] returned for it, if anything. */
    fun send(context: Context, device: Int, status: Int, receipt: ResultRelay.Receipt? = null) {
        app = context.applicationContext
        relay.finish(receipt, device, status)
        flush()
    }
    /** No outcome will come (a no-op after [send]). */
    fun cancel(receipt: ResultRelay.Receipt) = relay.cancel(receipt)

    private fun flush() {
        val app = app!!
        runCatching { writer.execute {
            if (!relay.hasWork) return@execute       // an earlier session already wrote it
            val own = Thread.currentThread()
            runCatching { BandLink.use(app, timeoutMs = 30_000, lockWaitMs = 3_000, who = "Home controls result", viaHolder = true, key = PATH) { files ->
                // Inside another holder's session (its thread) never wait for the cloud: write what there is and return.
                relay.serve(linger = Thread.currentThread() === own, contended = { BandLink.contended }) { files.write(PATH, it) }
            } }
                .onFailure { android.util.Log.w("BandResult", "status not delivered: ${it.message}") }
        } }
    }
}

/** Decides what the status file writes are; no Android, no link. [record] stores a device's new status, [table] is the whole file. */
class ResultRelay(private val record: (device: Int, status: Int) -> Unit, private val table: () -> ByteArray, private val lingerMs: Long = 13_000) {
    class Receipt internal constructor(internal val device: Int) { internal var told = false }
    private val lock = Object()
    private val waiting = ArrayList<Receipt>()
    private var dirty = false

    fun received(device: Int): Receipt = synchronized(lock) { Receipt(device).also { waiting += it; lock.notifyAll() } }
    fun finish(receipt: Receipt?, device: Int, status: Int) = synchronized(lock) {
        if (receipt != null) waiting.remove(receipt)   // from here on the interim can no longer overwrite the outcome
        record(device, status); dirty = true; lock.notifyAll()
    }
    fun cancel(receipt: Receipt) { synchronized(lock) { waiting.remove(receipt); lock.notifyAll() } }
    val hasWork: Boolean get() = synchronized(lock) { dirty || waiting.any { !it.told } }

    private fun next(): ByteArray? = synchronized(lock) {
        waiting.filter { !it.told }.forEach { it.told = true; record(it.device, Protocol.PHONE); dirty = true }
        if (!dirty) null else { dirty = false; table() }
    }
    /** Writes until nothing is left. With [linger] also waits (bounded) for the outcome of open commands, unless someone else wants the link. */
    fun serve(linger: Boolean, contended: () -> Boolean, write: (ByteArray) -> Unit) {
        val end = System.nanoTime() + lingerMs * 1_000_000
        while (true) {
            val bytes = next()
            if (bytes != null) {
                try { write(bytes) } catch (e: Throwable) { synchronized(lock) { dirty = true }; throw e }   // the next flush sends it
            } else if (!linger || !awaitWork(end, contended)) return
        }
    }
    private fun awaitWork(end: Long, contended: () -> Boolean): Boolean = synchronized(lock) {
        while (!hasWork) {
            if (waiting.isEmpty() || contended() || System.nanoTime() >= end) return false
            lock.wait(100)
        }
        true
    }
}
