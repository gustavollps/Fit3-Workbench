package dev.fit3.home

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.content.Context
import android.os.Handler
import android.os.Looper
import java.util.UUID

/** One RFCOMM session to the bonded band's file service, bounded in time. Needs BLUETOOTH_CONNECT. Blocking. */
object BandLink {
    private val SERVICE = UUID.fromString("db764ac8-4b08-7f25-aafe-59d03c27bae3")
    const val GPS_HOLDER = "GPS position feed"

    @SuppressLint("MissingPermission")
    fun bands(context: Context): List<BluetoothDevice> =
        (context.getSystemService(BluetoothManager::class.java).adapter?.bondedDevices ?: emptySet())
            .filter { (it.name ?: "").startsWith("Galaxy Fit3") }.sortedBy { it.address }

    /** One band session at a time in this process (to-do sync, remote install, the position feed): the band serves one file-service client. */
    private val gate = LinkGate<BandFiles>()

    /** True while some caller holds the band session (the live position feed holds it for hours). */
    val busy: Boolean get() = gate.busy
    /** True when a regular request cannot ask the cooperative GPS holder to yield. */
    val busyForRequests: Boolean get() = busy && holder?.label != GPS_HOLDER
    /** True while another caller waits for the session: a holder that only idles should end it. */
    val contended: Boolean get() = gate.waitingExclusive > 0
    /** Who holds the session now and since when, or null when it is free. */
    val holder: LinkHolder? get() = gate.holder
    /** Called (on any thread) whenever the holder changes. */
    val listeners get() = gate.listeners
    /** Set the current session's progress from its owning thread; null means unknown. */
    fun reportProgress(percent: Int?) = gate.reportProgress(percent)
    /** Progress of one step that owns the span [from]..[to] percent of the whole operation: [done] of [total] units (bytes, files, slots) are finished. */
    fun reportRange(from: Int, to: Int, done: Int, total: Int) {
        if (total > 0) reportProgress(from + ((to - from).toLong() * done.coerceIn(0, total) / total).toInt())
    }
    /** A file-transfer callback (`BandFiles.read/write` progress) that reports [from]..[to] percent. */
    fun rangeCallback(from: Int, to: Int): (Int, Int) -> Unit = { done, total -> reportRange(from, to, done, total) }
    /** "Band link: free" or "Band link: held by X (since 19:48, 12 min)". */
    fun statusLine(): String = LinkText.status(holder, System.currentTimeMillis())
    /** The BAND_BUSY text for what holds the link now; [fallback] when it is free again. */
    fun busyText(fallback: String): String = holder?.let { LinkText.busy(it, System.currentTimeMillis()) } ?: fallback
    /** For a long holder (declared with drains = true): run the short jobs others queued. Only between complete file operations. */
    fun drainPending(files: BandFiles) = gate.drain(files)

    /**
     * Waits at most [lockWaitMs] for the session, then fails with BAND_BUSY naming the holder ([who] labels this caller while it holds the link).
     * [drains]: the caller calls [drainPending] regularly (the position feed). [viaHolder] (+ [key], latest wins): when a draining holder has the link,
     * [work] runs inside the holder's session instead of failing; only for short writes.
     */
    fun <T> use(context: Context, timeoutMs: Long = 90_000, lockWaitMs: Long = 20_000, who: String = "unknown", drains: Boolean = false,
                viaHolder: Boolean = false, key: String? = null, idleMs: Long = 0, retryPauseMs: Long = RETRY_PAUSE_MS, cancelled: () -> Boolean = { false }, work: (BandFiles) -> T): T =
        run {
        BandLinkNotice.ensure(context.applicationContext)
        gate.run(who, lockWaitMs, drains, viaHolder, key, { w ->
            if (cancelled()) throw InterruptedException("Band session cancelled")
            open(context, timeoutMs, who, idleMs, retryPauseMs, cancelled, w)
        }, work)
        }

    /** Read-only setup-screen probe; does not test writing or firmware compatibility. */
    fun probeSetup(context: Context): Int = use(context, timeoutMs = 180_000, who = "Setup connection check") { files ->
        val bytes = files.read("/nand/system/font/FONT_ROBOTO_22_GBK_en.bin", limit = 8 * 1024 * 1024)
            ?: throw BandFiles.BandException("The band could not open the setup test file.")
        if (bytes.isEmpty()) throw BandFiles.BandException("The setup test file was empty.")
        bytes.size
    }

    @Volatile private var openSocket: android.bluetooth.BluetoothSocket? = null
    @Volatile private var aborted = false
    /** Ends the current session of the holder labelled [label] at once (closes its socket: its blocked connect or write fails, and its thread unwinds). False when that label does not hold the link. */
    fun abort(label: String): Boolean {
        if (holder?.label != label) return false
        aborted = true
        runCatching { openSocket?.close() }
        return true
    }

    /** Marks band traffic for the [use] idle watchdog (`idleMs`): a long transfer calls this on every block. */
    fun activity() { lastActivityMs = android.os.SystemClock.elapsedRealtime() }
    @Volatile private var lastActivityMs = 0L
    private const val IDLE_CHECK_MS = 10_000L

    /** Extra connect attempts after the first one (at most one retry). */
    const val CONNECT_RETRIES = 1
    /** Pause before the retry: a band idle for a long time may need seconds to bring its file service up (1 s was not enough in practice). */
    const val RETRY_PAUSE_MS = 5_000L
    private const val LOG = "BandLink"
    /** When the last session ended (any outcome), to log the idle gap before a connect; 0 = none yet in this process. */
    @Volatile private var lastEndMs = 0L

    @SuppressLint("MissingPermission")
    private fun <T> open(context: Context, timeoutMs: Long, who: String, idleMs: Long, retryPauseMs: Long, cancelled: () -> Boolean, work: (BandFiles) -> T): T {
        val adapter = context.getSystemService(BluetoothManager::class.java).adapter
        if (adapter == null || !adapter.isEnabled) throw LinkException(SyncError.BLUETOOTH_OFF, "Bluetooth is off.")
        val device = bands(context).firstOrNull() ?: throw LinkException(SyncError.BAND_UNREACHABLE, "No bonded \"Galaxy Fit3\" found.")
        val main = Handler(Looper.getMainLooper())
        val t0 = android.os.SystemClock.elapsedRealtime()
        val idle = if (lastEndMs == 0L) "none since process start" else "${(t0 - lastEndMs) / 1000}s"
        var connectedAt = 0L
        android.util.Log.i(LOG, "[$who] connect start, idle since last session: $idle")
        val timedOut = java.util.concurrent.atomic.AtomicBoolean(false)
        var socket = device.createRfcommSocketToServiceRecord(SERVICE)
        aborted = false; openSocket = socket
        val watchdog = Runnable { timedOut.set(true); runCatching { socket.close() } }
        main.postDelayed(watchdog, timeoutMs)
        // Optional idle watchdog for very long transfers: no [activity] for idleMs closes the socket, so a stalled band fails in minutes, not at timeoutMs.
        activity()
        val idleWatch = object : Runnable {
            override fun run() {
                if (android.os.SystemClock.elapsedRealtime() - lastActivityMs > idleMs) { timedOut.set(true); runCatching { socket.close() } }
                else main.postDelayed(this, IDLE_CHECK_MS)
            }
        }
        if (idleMs > 0) main.postDelayed(idleWatch, IDLE_CHECK_MS)
        try {
            // At most one retry, and only of the connect itself (nothing was sent yet, so nothing can repeat): the first attempt often fails and the second works.
            var attempt = 0
            while (true) {
                if (cancelled()) throw InterruptedException("Band session cancelled")
                val a0 = android.os.SystemClock.elapsedRealtime()
                try { socket.connect(); connectedAt = android.os.SystemClock.elapsedRealtime()
                    android.util.Log.i(LOG, "[$who] connect ok on attempt ${attempt + 1} after ${connectedAt - a0} ms (total ${connectedAt - t0} ms)"); break
                } catch (e: java.io.IOException) {
                    android.util.Log.w(LOG, "[$who] connect attempt ${attempt + 1} failed after ${android.os.SystemClock.elapsedRealtime() - a0} ms (timedOut=${timedOut.get()}): $e")
                    runCatching { socket.close() }
                    if (aborted) throw LinkException(SyncError.TIMEOUT, "The band session was ended.")
                    if (timedOut.get()) throw LinkException(SyncError.TIMEOUT, "The band did not answer in time.")
                    if (attempt++ >= CONNECT_RETRIES)
                        throw LinkException(SyncError.BAND_UNREACHABLE, "Could not connect to the band after ${attempt} tries (is Galaxy Wearable connected?).")
                    Thread.sleep(retryPauseMs)
                    if (aborted) throw LinkException(SyncError.TIMEOUT, "The band session was ended.")
                    socket = device.createRfcommSocketToServiceRecord(SERVICE); openSocket = socket
                }
            }
            if (cancelled()) throw InterruptedException("Band session cancelled")
            val avail = socket.inputStream.available()
            android.util.Log.i(LOG, "[$who] session start: phone ${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL} (Android ${android.os.Build.VERSION.RELEASE}), band bond=${device.bondState} type=${device.type}, $avail unsolicited B waiting right after connect")
            return work(BandFiles(socket.inputStream, socket.outputStream).also { f -> f.trace = { android.util.Log.i("BandFiles", "[$who] $it") } })
        } catch (e: java.io.IOException) {
            // A failure here after a good connect is not retried; log how far into the session it happened.
            if (connectedAt != 0L) android.util.Log.w(LOG, "[$who] failed ${android.os.SystemClock.elapsedRealtime() - connectedAt} ms after connect (timedOut=${timedOut.get()}): $e")
            if (timedOut.get() && e !is LinkException) throw LinkException(SyncError.TIMEOUT, "The band did not answer in time.")
            throw e
        } finally {
            main.removeCallbacks(watchdog); main.removeCallbacks(idleWatch); runCatching { socket.close() }; openSocket = null
            lastEndMs = android.os.SystemClock.elapsedRealtime()
            if (connectedAt != 0L) android.util.Log.i(LOG, "[$who] session closed after ${lastEndMs - connectedAt} ms")
        }
    }
}
