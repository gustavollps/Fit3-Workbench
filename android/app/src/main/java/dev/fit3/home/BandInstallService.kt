package dev.fit3.home

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.IBinder
import android.os.PowerManager
import android.util.Base64
import android.util.Log
import java.util.Collections
import java.util.concurrent.Executors

/**
 * Remote band installs started from adb (scripts/band-install: `am start-foreground-service`). The request returns at once; the work runs
 * here, in a connectedDevice foreground service holding a partial wake lock, so a frozen or killed background process cannot cut a
 * transfer short and the adb link may drop meanwhile. Tasks run one at a time in arrival order; their state goes to [log], which
 * [BandInstallReceiver] answers status queries from. Guarded in the manifest by android.permission.DUMP (the adb shell has it).
 *
 * Extras: task (id chosen by the PC), action LIST|INSTALL|REMOVE|TILES|SHORTCUTS|NOTICES|READ|STORAGE|PUSH, data (base64), sha256 (hex), slot (int), force (boolean), path (READ: a file on the band), lib (PUSH: a [BandLibs] id; the data is the staged file files/push/<id>.bin in the app's external files, never an extra).
 */
class BandInstallService : Service() {
    companion object {
        const val ACTION = "dev.fit3.home.action.BAND_TASK"
        private const val TAG = "Fit3BandInstall"
        private const val CHANNEL = "fit3-band-install"
        private const val NOTIFICATION = 7
        private const val MAX_QUEUED = 4
        private const val LINK_TIMEOUT_MS = 180_000L

        /** Everything running in this process for status queries: band tasks plus a firmware flash (which has its own foreground service). */
        fun activeTasks(): Set<String> = active.toSet() + listOfNotNull(FirmwareJob.task)
        /** Tasks queued or running in this process. */
        val active: MutableSet<String> = Collections.synchronizedSet(LinkedHashSet())
        @Volatile private var contact = 0L
        /** Records that the PC reached the companion (a task or a status query). */
        fun touch(c: Context) {
            contact = System.currentTimeMillis()
            c.applicationContext.getSharedPreferences("band-tasks", Context.MODE_PRIVATE).edit().putLong("contact", contact).apply()
        }
        /** The PC said its session ended (scripts/band-install on exit). */
        fun endSession(c: Context) {
            c.applicationContext.getSharedPreferences("band-tasks", Context.MODE_PRIVATE).edit().putLong("ended", System.currentTimeMillis()).apply()
        }
        fun sessionEnded(c: Context): Long = c.applicationContext.getSharedPreferences("band-tasks", Context.MODE_PRIVATE).getLong("ended", 0L)
        fun lastContact(c: Context): Long =
            if (contact > 0) contact else c.applicationContext.getSharedPreferences("band-tasks", Context.MODE_PRIVATE).getLong("contact", 0L).also { contact = it }

        fun log(c: Context): BandTaskLog {
            val p = c.applicationContext.getSharedPreferences("band-tasks", Context.MODE_PRIVATE)
            return BandTaskLog({ p.getString("tasks", null) }, { p.edit().putString("tasks", it).commit() })
        }
    }

    private val worker = Executors.newSingleThreadExecutor { Thread(it, "band-install") }
    private var lastStart = 0   // guarded by this

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        touch(this)
        // startForeground first: it must happen soon after every start-foreground-service, even for a request that is then refused.
        try { foreground("Band task starting") } catch (e: Exception) {
            Log.w(TAG, "cannot run in the foreground: $e")
            record(intent, TaskState.REJECTED, "the companion could not start its foreground service: ${e.message}")
            finishStart(startId); return START_NOT_STICKY
        }
        val now = System.currentTimeMillis()
        val req = try {
            val b64 = intent?.getStringExtra("data")
            val lib = intent?.getStringExtra("lib")
            val push = intent?.getStringExtra("action") == "PUSH"
            if (push) require(b64 == null) { "push does not take inline data" }
            val data = if (push) stagedLib(lib) else b64?.let { try { Base64.decode(it, Base64.DEFAULT) } catch (_: IllegalArgumentException) { throw IllegalArgumentException("data is not base64") } }
            BandRequest.of(intent?.getStringExtra("task"), intent?.getStringExtra("action"), data, intent?.getStringExtra("sha256"),
                if (intent?.hasExtra("slot") == true) intent.getIntExtra("slot", -1) else null, intent?.getBooleanExtra("force", false) ?: false, intent?.getStringExtra("path"), lib)
        } catch (e: Exception) {
            record(intent, TaskState.REJECTED, e.message ?: "bad request")
            if (intent?.getStringExtra("action") == "PUSH") BandLibs.find(intent.getStringExtra("lib"))?.let { stagingFile(it.id).delete() }
            finishStart(startId); return START_NOT_STICKY
        }
        val log = log(this)
        when {
            req.task in active || log.all().any { it.task == req.task } -> {
                Log.w(TAG, "${req.task}: task id already used"); finishStart(startId); return START_NOT_STICKY
            }
            active.size >= MAX_QUEUED -> { log.put(TaskRecord(req.task, req.action, TaskState.REJECTED, "$MAX_QUEUED tasks already waiting", now, now)); finishStart(startId); return START_NOT_STICKY }
        }
        synchronized(this) { active += req.task; lastStart = startId }
        log.put(TaskRecord(req.task, req.action, TaskState.QUEUED, "", now))
        worker.execute { run(req) }
        return START_NOT_STICKY
    }

    private fun run(req: BandRequest) {
        val log = log(this)
        val started = System.currentTimeMillis()
        val lock = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "fit3:band-install")
        lock.acquire(LINK_TIMEOUT_MS + 30_000)
        try {
            foreground(label(req))
            log.put(TaskRecord(req.task, req.action, TaskState.RUNNING, "", started))
            val result = try {
                if (req.action == "PUBLISH_PRIVATE") {
                    BandAppUpdates.publish(BandApps.load(assets), java.io.File(filesDir, BandAppUpdates.DIR), req.path!!, req.expectedHash!!)
                    TaskState.DONE to "Published private update for ${req.path} (${req.expectedHash})"
                } else {
                    if (android.os.Build.VERSION.SDK_INT >= 31 && checkSelfPermission(android.Manifest.permission.BLUETOOTH_CONNECT) != android.content.pm.PackageManager.PERMISSION_GRANTED)
                        throw IllegalStateException("Nearby devices permission not granted to the companion")
                    TaskState.DONE to BandLink.use(this, LINK_TIMEOUT_MS, who = "Band install/read (${req.action.lowercase()})") { files ->
                        // The lock covers only choosing and verifying the bytes; holding it through the band session would block the main thread's
                        // BandAppUpdates.load() (Band apps tab opened during a PC install) for the whole install.
                        val actual = if (req.action == "INSTALL" || req.action == "INSTALL_PRIVATE") BandAppUpdates.serialized {
                            if (req.action == "INSTALL_PRIVATE") req.copy(action = "INSTALL", data = BandAppUpdates.load(this).privateBytes(req.path!!, req.expectedHash!!))
                            else { BandAppUpdates.load(this).checkGenericInstall(req.data!!); req }
                        } else req
                        actual.perform(files, save = ::saveRead, pushed = { BandLibs.store(this).put(it) }, progress = BandLink::reportProgress, hint = BandAppsCache.load(this)?.table?.takeIf { !DesyncStore.isFlagged(this, BandSection.APPS) }, installed = ::updateCache)
                    }
                }
            } catch (e: Exception) { TaskState.FAILED to (e.message ?: e.javaClass.simpleName) }
            // The PC tool changes band files the phone keeps copies of and does not update them (apart from the app table of an install): mark them in doubt.
            if (result.first == TaskState.DONE) when (req.action) {
                "REMOVE" -> DesyncStore.flag(this, BandSection.APPS, "an app was removed by the PC tool")
                "TILES" -> DesyncStore.flag(this, BandSection.TILES, "the tile settings were written by the PC tool")
                "SHORTCUTS" -> DesyncStore.flag(this, BandSection.SHORTCUTS, "the shortcuts were written by the PC tool")
            }
            log.put(TaskRecord(req.task, req.action, result.first, result.second, started, System.currentTimeMillis()))
            Log.i(TAG, "${req.task} ${req.action} -> ${result.first}: ${result.second.replace('\n', ' ')}")
        } finally {
            if (lock.isHeld) lock.release()
            if (req.action == "PUSH") BandLibs.find(req.lib)?.let { stagingFile(it.id).delete() }
            synchronized(this) { active -= req.task; finishStart(null) }
        }
    }

    /** Keeps the app-table cache in step with an install: a full scan seeds it, a one-slot update changes that slot and keeps the time of the last full read. */
    private fun updateCache(done: BandInstall.Installed) {
        val table = done.table ?: return
        if (done.scanned) DesyncStore.clear(this, BandSection.APPS) else if (done.hintMismatch) DesyncStore.flag(this, BandSection.APPS, "a slot on the band was not as the phone remembered it")
        val at = if (done.scanned) System.currentTimeMillis() else BandAppsCache.load(this)?.at ?: return
        runCatching { BandAppsCache.save(this, table, at) }
    }

    /** Stops the service once nothing is waiting; stopSelf(lastStart) is a no-op if a newer start was delivered meanwhile. */
    private fun finishStart(startId: Int?) = synchronized(this) {
        if (startId != null && startId > lastStart) lastStart = startId
        if (active.isEmpty()) stopSelf(lastStart)
    }

    private fun record(intent: Intent?, state: TaskState, detail: String) {
        val task = intent?.getStringExtra("task")?.takeIf { Regex("[A-Za-z0-9._-]{1,40}").matches(it) } ?: return
        val now = System.currentTimeMillis()
        val log = log(this)
        if (log.all().none { it.task == task }) log.put(TaskRecord(task, intent.getStringExtra("action") ?: "?", state, detail, now, now))
    }

    /** Raw files read from the band, kept in the app's private storage (pull with `adb exec-out run-as dev.fit3.home cat files/bandread/<name>`). */
    private fun saveRead(name: String, data: ByteArray) {
        val dir = java.io.File(filesDir, "bandread").apply { mkdirs() }
        java.io.File(dir, name.replace(Regex("[^A-Za-z0-9._-]"), "_")).writeBytes(data)
    }

    /** Where scripts/band-install push stages a file for a catalog library: the app's external files, derived from the id only (never from a path in the request). */
    private fun stagingFile(id: String) = java.io.File(getExternalFilesDir(null), "push/$id.bin")

    /** The staged bytes of library [id], or null when the id is unknown (the request check then refuses it). Reads at most one byte over the cap, so an oversize file is refused without loading it. */
    private fun stagedLib(id: String?): ByteArray? {
        val lib = BandLibs.find(id) ?: return null
        val f = stagingFile(lib.id)
        if (!f.isFile) throw IllegalArgumentException("no staged file for ${lib.id}")
        return f.inputStream().use { it.readNBytes(lib.maxBytes + 1) }
    }

    private fun label(r: BandRequest) = when (r.action) {
        "PUSH" -> "Copying ${r.lib} to the band"
        "PUBLISH_PRIVATE" -> "Updating the private app catalog"
        "INSTALL_PRIVATE" -> "Installing a private app update on the band"
        "INSTALL" -> "Installing ${runCatching { F3x.parse(r.data!!).name }.getOrDefault("an app")} on the band"
        "REMOVE" -> "Clearing band slot ${r.slot}"
        "TILES" -> "Writing the band's tile config"
        "SHORTCUTS" -> "Writing the band's shortcuts config"
        "NOTICES" -> "Reading the band's notice history"
        "READ" -> "Reading a file from the band"
        "STORAGE" -> "Checking the band storage (read only)"
        else -> "Reading the band's app slots"
    }

    private fun foreground(text: String) {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, "Band installs", NotificationManager.IMPORTANCE_LOW))
        val n = Notification.Builder(this, CHANNEL).setSmallIcon(R.drawable.ic_notification_band).setContentTitle("Fit 3 Companion")
            .setContentText(text).setOngoing(true).setOnlyAlertOnce(true).build()
        if (android.os.Build.VERSION.SDK_INT >= 29) startForeground(NOTIFICATION, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        else startForeground(NOTIFICATION, n)
    }

    override fun onDestroy() { worker.shutdown(); super.onDestroy() }
}
