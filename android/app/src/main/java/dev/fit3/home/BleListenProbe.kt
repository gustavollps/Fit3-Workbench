package dev.fit3.home

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothProfile
import android.content.Context
import android.os.SystemClock
import java.util.UUID

/**
 * Fast Home controls over BLE (docs/ble-reserved-seq-probe.md). Connects to the bonded band over GATT, enables notifications on
 * the watch-to-phone characteristic and decodes service-7 replies; a reserved seq_id 0xFFFFFFFE reply `F3C1:<ii>:<dd>` is a Home
 * controls command ([BleCommands], [BleCommandRoute]). Fully passive: it never writes the CCCD, a characteristic or an MTU request.
 * The characteristic is Samsung Accessory's own SAP channel. The band sends its SAP handshake offer when notifications are first
 * enabled on a link; a CCCD write from this app landed first, Accessory missed the offer, and the band dropped the whole link about
 * 10 s later, in a loop (S24 FE logcat, 2026-12-22). So only Android's local [BluetoothGatt.setCharacteristicNotification] is
 * called: Accessory's own CCCD write enables notifications at the band, and Android delivers them to every registered client.
 * In-memory log only, and no content of other traffic: the same characteristic carries the user's private Wearable traffic, so only counters are kept for it.
 * Hosted by [BleListenService] (foreground service), which reconnects after a drop.
 */
object BleListenProbe {
    val SERVICE: UUID = UUID.fromString("00001a1a-0000-1000-8000-00805f9b34fb")
    val NOTIFY: UUID = UUID.fromString("797ae4e9-2e58-4fe8-b48d-b5c79599fb9b")
    const val MAX_LINES = 100
    const val MAX_COMMAND_LINES = 10

    private val lines = ArrayDeque<String>()
    private val commandLines = ArrayDeque<String>()
    private val perService = java.util.TreeMap<Int, Long>()
    private val parser = BleFrameParser()
    private var gatt: BluetoothGatt? = null
    private val stamp = java.text.SimpleDateFormat("HH:mm:ss.SSS", java.util.Locale.US)
    @Volatile var running = false; private set
    /** Decoded service-7 replies, and wall-clock ms of the last reserved-seq one / accepted command (0 = none); since the last fresh [start]. */
    @Volatile var replyCount = 0; private set
    @Volatile var lastReservedAt = 0L; private set
    @Volatile var lastCommandAt = 0L; private set
    /** Notifications received on the watch-to-phone characteristic (a counter only). */
    @Volatile var notifications = 0L; private set
    @Volatile private var commands = newCommands()
    @Volatile private var appContext: Context? = null
    val ignoredFrames get() = commands.ignored
    val duplicateFrames get() = commands.duplicates
    /** Called (on a binder thread) when a connection attempt ended or the link dropped; [onConnected] when the link came up. */
    @Volatile var onDisconnected: (() -> Unit)? = null
    @Volatile var onConnected: (() -> Unit)? = null

    private fun newCommands() = BleCommands { SystemClock.elapsedRealtime() }

    fun formatTime(ms: Long): String = synchronized(lines) { stamp.format(java.util.Date(ms)) }

    fun text(): String = synchronized(lines) { lines.joinToString("\n") }

    /** The last [MAX_COMMAND_LINES] reserved-seq / command lines: the only frame content that is ever kept. */
    fun commandText(): String = synchronized(lines) { commandLines.joinToString("\n") }

    /** Decoded messages per service number, e.g. "svc 7: 3". Counters only. */
    fun serviceCounts(): String = synchronized(perService) { perService.entries.joinToString(", ") { "svc ${it.key}: ${it.value}" } }

    fun log(s: String) {
        synchronized(lines) {
            lines.addLast(stamp.format(java.util.Date()) + " " + s)
            while (lines.size > MAX_LINES) lines.removeFirst()
        }
        // Mirrored to logcat so a PC can read the same lines (never frame content beyond what the card keeps). Not mocked in unit tests.
        runCatching { android.util.Log.i("BleListen", s) }
    }

    private fun commandLine(s: String) {
        synchronized(lines) {
            commandLines.addLast(stamp.format(java.util.Date()) + " " + s)
            while (commandLines.size > MAX_COMMAND_LINES) commandLines.removeFirst()
        }
        log(s)
    }

    /** Starts listening; [clear] empties the log and counters (a fresh start), false keeps them (a restart). Returns false if no band could be used. */
    @Synchronized fun start(context: Context, clear: Boolean = true): Boolean {
        if (running) return true
        appContext = context.applicationContext
        if (clear) {
            synchronized(lines) { lines.clear(); commandLines.clear() }; synchronized(perService) { perService.clear() }
            replyCount = 0; lastReservedAt = 0L; lastCommandAt = 0L; notifications = 0L; commands = newCommands()
        }
        synchronized(parser) { parser.reset() }
        running = true
        return connect(context)   // running stays true on failure: the service retries or stops (and stop() clears it)
    }

    /** One connection attempt (closes any previous GATT first). Does not clear the log. */
    @SuppressLint("MissingPermission")
    @Synchronized fun connect(context: Context): Boolean {
        if (!running) return false
        runCatching { gatt?.close() }; gatt = null
        synchronized(parser) { parser.reset() }
        val band = runCatching { BandProbe.bands(context).firstOrNull() }.getOrElse { log("Cannot list bonded devices: ${it.javaClass.simpleName}: ${it.message}"); return false }
        if (band == null) { log("No bonded \"Galaxy Fit3\" found."); return false }
        log("Connecting to the band (autoConnect=true, like Samsung's Accessory service: the controller reconnects by itself). Nothing is written to the band.")
        return try { gatt = band.connectGatt(context.applicationContext, true, callback, BluetoothDevice.TRANSPORT_LE); true }
        catch (e: Exception) { log("connectGatt failed: ${e.javaClass.simpleName}: ${e.message}"); false }
    }

    @SuppressLint("MissingPermission")
    @Synchronized fun stop() {
        val g = gatt; gatt = null
        if (g != null) runCatching { g.disconnect(); g.close() }
        if (running) log("Stopped: disconnected and closed the GATT.")
        running = false
    }

    private val callback = object : BluetoothGattCallback() {
        @SuppressLint("MissingPermission")
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            if (synchronized(this@BleListenProbe) { g !== gatt }) return   // (waits for connect() to assign gatt) a stale callback of a GATT we already closed
            log("Connection state: ${stateName(newState)} (status=$status)")
            if (status != 0 || newState == BluetoothProfile.STATE_DISCONNECTED) {
                log("Link down (status=$status).")
                synchronized(this@BleListenProbe) { runCatching { g.close() }; if (gatt === g) gatt = null }
                onDisconnected?.invoke()
            } else if (newState == BluetoothProfile.STATE_CONNECTED) {
                onConnected?.invoke()
                log("Discovering services (no MTU request).")
                if (!g.discoverServices()) log("discoverServices() returned false")
            }
        }

        @SuppressLint("MissingPermission")
        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            val svc = g.getService(SERVICE)
            val ch = svc?.getCharacteristic(NOTIFY)
            log("Services discovered (status=$status): service 1a1a present=${svc != null}; notify characteristic present=${ch != null}")
            if (ch == null) return
            // Local registration only, never a CCCD write (see the class comment): Samsung Accessory enables notifications at the band.
            val okLocal = g.setCharacteristicNotification(ch, true)
            log("Listening (local registration=$okLocal; no CCCD write, Samsung Accessory enables notifications).")
        }

        // API 33+ delivers here; older versions use the deprecated overload below.
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) = handle(c, value)

        @Suppress("DEPRECATION")
        @Deprecated("Pre-API-33 callback")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            if (android.os.Build.VERSION.SDK_INT < 33) handle(c, c.value ?: ByteArray(0))
        }
    }

    /**
     * Only a service-7 reply with a reserved seq_id is looked at: 0xFFFFFFFE with a valid F3C1 text becomes a command
     * ([BleCommands.accept]); anything else on a reserved seq is counted as ignored. Nothing else is logged.
     */
    private fun handle(c: BluetoothGattCharacteristic, value: ByteArray) {
        if (c.uuid != NOTIFY) return
        notifications++
        val frames = synchronized(parser) { parser.feed(value) }
        // Counters only (notifications, per-service counts, ignored/repeat frames): no per-packet log and never message content.
        for (f in frames) {
            val msg = f.assembled ?: continue
            val svc = f.assembledService ?: continue
            synchronized(perService) { perService[svc] = (perService[svc] ?: 0L) + 1 }
            if (svc != 7) continue
            val r = BleFrameParser.decodeReply(msg)
            if (r == null) continue
            replyCount++
            if (!r.reserved) continue
            lastReservedAt = System.currentTimeMillis()
            if (r.seq != BleCommands.RESERVED_SEQ) { commandLine("reserved seq 0x%08X: ignored".format(r.seq)); continue }
            val ctx = appContext
            if (r.text.startsWith(BleCommands.TEXT_TAG)) {
                val t = commands.acceptText(r.text)
                when {
                    t == null -> commandLine("0xFFFFFFFE text frame not accepted (malformed, or a repeat within 15 s)")
                    ctx == null -> commandLine("text command id %02X: no context".format(t.id))
                    else -> if (BandTextCommands.dispatch(ctx, t.text)) { lastCommandAt = lastReservedAt; commandLine("text command id %02X dispatched".format(t.id)) } else commandLine("text command id %02X not a known command".format(t.id))
                }
                continue
            }
            val p = commands.accept(r.text)
            when {
                p == null -> commandLine("0xFFFFFFFE frame not accepted (malformed, or a repeat within 15 s)")
                ctx == null -> commandLine("command id %02X device %d: no context".format(p.id, p.device))
                BleCommandRoute.submit(ctx, p) -> { lastCommandAt = lastReservedAt; commandLine("command id %02X device %d queued".format(p.id, p.device)) }
                else -> commandLine("command id %02X device %d dropped: queue full".format(p.id, p.device))
            }
        }
    }

    private fun stateName(s: Int) = when (s) {
        BluetoothProfile.STATE_CONNECTED -> "CONNECTED"; BluetoothProfile.STATE_DISCONNECTED -> "DISCONNECTED"
        BluetoothProfile.STATE_CONNECTING -> "CONNECTING"; BluetoothProfile.STATE_DISCONNECTING -> "DISCONNECTING"; else -> "state$s"
    }
}
