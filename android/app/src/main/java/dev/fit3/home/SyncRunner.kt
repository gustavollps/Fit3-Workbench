package dev.fit3.home

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.os.Messenger
import java.util.concurrent.CopyOnWriteArrayList

/**
 * The to-do sync shared by the app's screens: one run at a time on its own thread,
 * a request during a run queues exactly one more. State is observable through [listeners] (called on the worker thread).
 */
object SyncRunner {
    private val coordinator = SyncCoordinator<Messenger>()
    @Volatile var status: SyncStatus? = null
        private set
    val listeners = CopyOnWriteArrayList<(SyncStatus) -> Unit>()
    /** Optional listener for clients awaiting a result. */
    @Volatile var clientSink: ((Messenger, SyncStatus) -> Unit)? = null

    fun isRunning() = coordinator.isRunning()

    fun request(context: Context, client: Messenger? = null): SyncCoordinator.Start {
        val app = context.applicationContext
        val start = coordinator.request(client)
        if (start == SyncCoordinator.Start.STARTED) {
            Thread({
                coordinator.drive({ syncOnce(app) }) { s, clients ->
                    status = s
                    if (s.state != SyncPhase.SYNCING) LastSync.save(app, s)
                    listeners.forEach { runCatching { it(s) } }
                    clients.forEach { c -> runCatching { clientSink?.invoke(c, s) } }
                }
            }, "todo-sync").start()
        }
        return start
    }

    /** One pass: read the band's marks into the local lists, then write a new snapshot. Blocking. */
    fun syncOnce(context: Context, source: TodoSource = LocalTodoSource(context)): SyncStatus {
        if (android.os.Build.VERSION.SDK_INT >= 31 && context.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED)
            return SyncStatus.error(SyncError.PERMISSION, "Allow Nearby devices for this app.")
        return try {
            val r = BandLink.use(context, who = "To-do sync") { TodoSync.run(it, source, PrefsSyncState(context), System.currentTimeMillis() / 1000, BandLink::reportProgress) }
            SyncStatus.done(r.marksApplied, r.items, r.marksNote)
        } catch (e: Exception) { SyncErrors.classify(e) }
    }
}

/** The last finished sync, kept so the screen can show it after the app restarts. */
object LastSync {
    class Entry(val time: Long, val status: SyncStatus)
    private fun prefs(c: Context) = c.getSharedPreferences("todo-sync-last", Context.MODE_PRIVATE)
    fun save(c: Context, s: SyncStatus) {
        prefs(c).edit().putLong("time", System.currentTimeMillis()).putString("state", s.state.name).putInt("marked", s.marked).putInt("sent", s.sent)
            .putString("error", s.error?.name).putString("message", s.message).apply()
    }
    fun load(c: Context): Entry? {
        val p = prefs(c); val time = p.getLong("time", 0); if (time == 0L) return null
        val state = runCatching { SyncPhase.valueOf(p.getString("state", "")!!) }.getOrNull() ?: return null
        val error = p.getString("error", null)?.let { n -> runCatching { SyncError.valueOf(n) }.getOrNull() }
        return Entry(time, SyncStatus(state, p.getInt("marked", 0), p.getInt("sent", 0), error, p.getString("message", "") ?: ""))
    }
}
