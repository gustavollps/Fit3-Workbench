package dev.fit3.home

import android.content.Context

/** The status of a command, sent to the band over its file service instead of as a notification: the controls
 *  notification must stay untouched (the band replies to its seq_id). A 48-byte file, entry d-1 = {seq, status} for
 *  device d (1..24): each finished command bumps its device's seq (1..255, never 0, kept across restarts) and sets
 *  the status. The band remembers the seq it saw when it sent a command and takes the first different one, so
 *  several commands can be in flight and the file can be rewritten whole at any time (watch/notice.h).
 *  One short RFCOMM session per write, best effort: when the band is busy or out of reach the band app times out. */
object BandResult {
    const val PATH = "/user/home_result.bin"
    private const val PREFS = "band-result"
    private const val SIZE = 48
    /** Pure: the table after device [device] finished with [status]. */
    fun record(table: ByteArray, device: Int, status: Int): ByteArray {
        require(device in 1..24 && status in 1..5 && table.size == SIZE)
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
    /** One writer thread, so the command job never waits for the band. Each write sends the newest table. */
    private val writer = java.util.concurrent.Executors.newSingleThreadExecutor { r -> Thread(r, "band-result").apply { isDaemon = true } }
    fun send(context: Context, device: Int, status: Int) {
        val app = context.applicationContext
        update(app, device, status)
        runCatching { writer.execute {
            runCatching { BandLink.use(app, timeoutMs = 20_000, lockWaitMs = 3_000, who = "Home controls result", viaHolder = true, key = PATH) {
                it.write(PATH, current(app))
            } }
                .onFailure { android.util.Log.w("BandResult", "status not delivered: ${it.message}") }
        } }
    }
}
