package dev.fit3.home

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.os.SystemClock

/**
 * The execution core shared by the notification route ([CommandJob]) and the BLE route ([BleCommandRoute]): run one validated
 * command on the Tuya backend, log the outcome, and report the status to the band (the result file, [BandResult]).
 */
object CommandRunner {
    /** [send] reports (device, status) to the band; the caller decides whether it still may (the job skips it when stopped). */
    fun run(settings: Settings, command: Command, backend: Backend = Backend(settings), log: (String) -> Unit = { android.util.Log.i("CommandJob", it) }, send: (device: Int, status: Int) -> Unit): Reply {
        val reply = backend.execute(command)
        // The outcome is only logged: nothing is posted to the band after a command.
        val message = if (reply.status == Protocol.ACCEPTED) "${Settings.commandLabels[command.device - 1]} accepted" else "Failed/unknown (${reply.status}); do not retry blindly"
        log(message)
        send(command.device, reply.status)
        return reply
    }
}

/**
 * BLE route: a [BleCommands.Parsed] command goes through the same admission (8 deep) as the notification route, a persisted
 * tombstone (a retry can never double-toggle a scene) and the existing [Execution.worker], never JobScheduler.
 * The worker takes one task at a time and rejects while busy, so commands wait here and are drained; a command older than
 * [BleCommands.DEDUPE_MS] when its turn comes is dropped with status 4, which the band shows as "No result" (the phone had the command).
 */
object BleCommandRoute {
    private class Item(val parsed: BleCommands.Parsed, val stamp: Long, val wallMs: Long, val receipt: ResultRelay.Receipt)
    private val pending = ArrayDeque<Item>()
    private val main by lazy { Handler(Looper.getMainLooper()) }
    @Volatile var executed = 0; private set
    @Volatile var dropped = 0; private set

    fun tombstoneKey(id: Int, device: Int, wallMs: Long) = "ble-%02X-%02d-%d".format(java.util.Locale.US, id, device, wallMs / BleCommands.DEDUPE_MS)

    /** Returns false when the queue is full (the command is dropped and the band times out, like the notification route). */
    fun submit(context: Context, parsed: BleCommands.Parsed): Boolean {
        val app = context.applicationContext
        val stamp = WorkAdmission.claim(app)
        if (stamp == null) { dropped++; return false }
        val receipt = BandResult.received(app, parsed.device)   // the band shows "Phone OK" while this waits and runs
        synchronized(pending) { pending.addLast(Item(parsed, stamp, System.currentTimeMillis(), receipt)) }
        kick(app)
        return true
    }

    private fun kick(app: Context) {
        val empty = synchronized(pending) { pending.isEmpty() }
        if (empty) return
        try { Execution.worker.submit { drain(app) } }
        catch (_: java.util.concurrent.RejectedExecutionException) { main.postDelayed({ kick(app) }, 500) }   // busy: try again shortly
    }

    private fun drain(app: Context) {
        while (true) {
            val item = synchronized(pending) { pending.removeFirstOrNull() } ?: return
            try { runOne(app, item) }
            catch (e: Exception) { android.util.Log.w("BleCommand", "Command failed before dispatch: ${e.javaClass.simpleName}") }
            finally { BandResult.cancel(item.receipt); WorkAdmission.release(app, item.stamp) }
        }
    }

    private fun runOne(app: Context, item: Item) {
        val p = item.parsed
        val age = SystemClock.elapsedRealtime() - p.arrivedAt
        if (age !in 0..BleCommands.DEDUPE_MS) { dropped++; BandResult.send(app, p.device, 4, item.receipt); return }
        val settings = SettingsStore(app).load() ?: run { dropped++; BandResult.send(app, p.device, 4, item.receipt); return }
        val command = Notifications.parse(Settings.commandLabels[p.device - 1], 1) ?: run { dropped++; BandResult.send(app, p.device, 4, item.receipt); return }
        if (!WorkAdmission.beginDispatchKey(app, tombstoneKey(p.id, p.device, item.wallMs))) { dropped++; BandResult.send(app, p.device, 4, item.receipt); return }
        executed++
        CommandRunner.run(settings, command) { d, s -> BandResult.send(app, d, s, item.receipt) }
    }
}
