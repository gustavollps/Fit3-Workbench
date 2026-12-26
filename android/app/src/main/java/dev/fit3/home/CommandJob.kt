package dev.fit3.home

import android.app.job.JobParameters
import android.app.job.JobService
import android.content.Context
import android.os.SystemClock
import java.util.concurrent.Future
import java.util.concurrent.atomic.AtomicBoolean

/** OS scheduled background execution: a notification broadcast only validates and enqueues. */
class CommandJob : JobService() {
    private var stopped = AtomicBoolean(false)
    private var task: Future<*>? = null
    private val currentIssued = java.util.concurrent.atomic.AtomicLong(-1)
    override fun onStartJob(params: JobParameters): Boolean {
        val stop = AtomicBoolean(false)
        stopped = stop
        task = try { Execution.worker.submit {
            try {
                while (!stop.get()) {
                    val item = params.dequeueWork() ?: break
                    val issued = item.intent.getLongExtra("issued", -1)
                    currentIssued.set(issued)
                    val age = SystemClock.elapsedRealtime() - issued
                    if (issued < 0 || age !in 0..15000) {
                        item.intent.getStringExtra("command")?.let { text -> SettingsStore(this).load()?.let { Notifications.parse(text, 1) } }?.let { BandResult.send(this, it.device, 4) }
                        WorkAdmission.release(this, issued)
                        params.completeWork(item)
                        continue
                    }
                    val settings = SettingsStore(this).load()
                    val command = settings?.let { Notifications.parse(item.intent.getStringExtra("command") ?: "", 1) }
                    if (command != null && settings != null && settings.revision == item.intent.getStringExtra("revision") && !stop.get()) {
                        val nonce = item.intent.getStringExtra("request_id") ?: ""
                        if (!WorkAdmission.beginDispatch(this, nonce)) {
                            WorkAdmission.release(this, issued)
                            params.completeWork(item)
                            continue
                        }
                        val receipt = BandResult.received(this, command.device)
                        try { CommandRunner.run(settings, command) { device, status -> if (!stop.get()) BandResult.send(this, device, status, receipt) } }
                        finally { BandResult.cancel(receipt) }
                    }
                    if (!stop.get()) { WorkAdmission.release(this, issued); params.completeWork(item) }
                }
            } catch (_: Exception) {
                android.util.Log.w("CommandJob", "Background command interrupted; verify device before reissuing")
            } finally { if (!stop.get()) jobFinished(params, false) }
        } } catch (_: java.util.concurrent.RejectedExecutionException) {
            return false
        }
        return true
    }
    override fun onStopJob(params: JobParameters): Boolean {
        stopped.set(true)
        task?.cancel(true)
        // A stopped scene command must never be retriggered.
        if (WorkAdmission.release(this, currentIssued.get())) android.util.Log.w("CommandJob", "Command interrupted/unknown; verify device before reissuing")
        return false
    }
    override fun onDestroy() { stopped.set(true); task?.cancel(true); super.onDestroy() }
}

/** One queued command at a time; expiry uses boot-relative time, never wall-clock time. */
object WorkAdmission {
    /** Commit before network: process death after dispatch cannot cause a second toggle. */
    @Synchronized fun beginDispatch(context: Context, nonce: String): Boolean {
        if (runCatching { java.util.UUID.fromString(nonce) }.isFailure) return false
        return commitTombstone(context, nonce)
    }
    /** Same persisted tombstone for the BLE route, whose key is `ble-<id>-<device>-<arrival bucket>` (not a UUID). */
    @Synchronized fun beginDispatchKey(context: Context, key: String): Boolean {
        if (!key.startsWith("ble-")) return false
        return commitTombstone(context, key)
    }
    private fun commitTombstone(context: Context, nonce: String): Boolean {
        val prefs = context.getSharedPreferences("scene-dispatch", Context.MODE_PRIVATE)
        val dispatched = prefs.getStringSet("ids", emptySet())!!.toMutableSet()
        if (nonce in dispatched) return false
        dispatched.add(nonce)
        // At most one job is queued. Retaining recent tombstones also covers process restarts. The set has no
        // order, so never evict the tombstone being committed (the only one whose work item can still be redelivered).
        while (dispatched.size > 128) dispatched.remove(dispatched.first { it != nonce })
        return prefs.edit().putStringSet("ids", dispatched).commit()
    }
    fun cancel(context: Context) {
        clear(context)
        context.getSystemService(android.app.job.JobScheduler::class.java).cancel(123)
    }
    /** Commands waiting for their turn (issued stamps, boot-relative ms). Several may queue: the band lets every
     *  button be pressed while another is sending. A command older than 15 s is dropped when its turn comes, as
     *  before (the band reports "No reply" for it), so a queue never replays stale scene toggles. */
    const val MAX_QUEUED = 8
    private val queued = ArrayList<Long>()
    @Synchronized fun clear(context: Context) { queued.clear() }
    @Synchronized fun claim(context: Context): Long? {
        val now = SystemClock.elapsedRealtime()
        queued.removeAll { now - it !in 0..15000 }
        if (queued.size >= MAX_QUEUED) return null
        queued.add(now)
        return now
    }
    @Synchronized fun release(context: Context, issued: Long): Boolean = queued.remove(issued)
}
