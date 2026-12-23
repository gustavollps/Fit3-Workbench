package dev.fit3.home

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.os.BatteryManager
import android.os.IBinder
import android.os.PowerManager
import android.util.Log
import java.io.File
import java.util.concurrent.CopyOnWriteArraySet
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

/** What the screen shows while a flash runs; set by [FirmwareFlashService] on its worker thread, read on the UI thread. */
object FirmwareJob {
    val running = AtomicBoolean(false)
    val stopRequested = AtomicBoolean(false)
    @Volatile var task: String? = null
    private var committed = false
    /** True once the update command is certain to be sent. */
    val isCommitted: Boolean @Synchronized get() = committed
    /** Atomic with [requestStop]: exactly one of them wins. */
    @Synchronized fun commit(): Boolean { if (stopRequested.get()) return false; committed = true; return true }
    @Synchronized fun requestStop(): Boolean { if (committed) return false; stopRequested.set(true); return true }
    @Synchronized fun reset() { committed = false; stopRequested.set(false) }
    @Volatile var stage: FirmwareFlash.Stage? = null
    @Volatile var percent = 0
    @Volatile var text = ""
    val listeners = CopyOnWriteArraySet<() -> Unit>()
    fun changed() { listeners.forEach { runCatching { it() } } }
    /** After the OTA command started the stop button no longer does anything. */
    val stoppable: Boolean get() = running.get() && !isCommitted && stage.let { it == null || it == FirmwareFlash.Stage.VALIDATING || it == FirmwareFlash.Stage.UPLOADING || it == FirmwareFlash.Stage.VERIFYING }
}

/**
 * Flashes a firmware package to the band: a connectedDevice foreground service holding a partial wake lock for the 20 to 40 minutes the PC procedure takes
 * ([FirmwareFlash]), so a frozen or killed background process cannot cut it short. It refuses to start unless [FirmwareRequirements] hold, and validates the package
 * itself before any byte goes to the band. Started only by the Settings > Advanced > Firmware card (the service is not exported: the PC cannot start a flash).
 * Its state is kept in [BandInstallService.log] (so `band-install status` follows it) and in the [flashLog] shown by the card.
 *
 * Extras: task (id), file (a path inside the app's firmware folders), sha256 (hex of the file), confirm ("FLASH", as the PC tool asks you to type), start_update (default true), label.
 */
class FirmwareFlashService : Service() {
    companion object {
        const val ACTION_FLASH = "dev.fit3.home.action.FIRMWARE_FLASH"
        const val ACTION_STOP = "dev.fit3.home.action.FIRMWARE_STOP"
        /** Step two of a two-step flash: sends only the update command for the package an earlier [ACTION_FLASH] with start_update false uploaded and verified. Extras: task, confirm ("FLASH"). */
        const val ACTION_UPDATE = "dev.fit3.home.action.FIRMWARE_UPDATE"
        /**
         * Checks the package waiting in the band's OTA file with the Storage manager's HASH op instead of the 17-minute read-back: the band hashes the file itself and the
         * companion compares digest and size with the package it uploaded. Needs the Storage manager (1.6+) open on the band. Extras: task, sha256 (the package), size.
         * A match sets [verified]; nothing is sent or installed.
         */
        const val ACTION_HASH_VERIFY = "dev.fit3.home.action.FIRMWARE_HASH_VERIFY"
        private const val TAG = "Fit3Firmware"
        private const val CHANNEL = "fit3-firmware"
        private const val RESULT_CHANNEL = "fit3-firmware-result"
        private const val NOTIFICATION = 8
        private const val RESULT_NOTIFICATION = 9
        private const val WAKE_MS = 100 * 60_000L
        private val TASK_ID = Regex("[A-Za-z0-9._-]{1,40}")

        /** Where the screen keeps the chosen package (private), and where `adb push` may leave one (the app's external files, which the adb shell can write). */
        fun stagedFile(c: Context) = File(File(c.filesDir, "firmware").apply { mkdirs() }, "staged.bin")
        /** Where a recognised package is kept by name (pushed with run-as, or copied there): the card uses it without the picker and the flash never deletes it. */
        fun storedFile(c: Context, e: FirmwareCatalog.Entry) = File(File(c.filesDir, "firmware").apply { mkdirs() }, e.file)
        fun allowedDirs(c: Context): List<File> = listOfNotNull(File(c.filesDir, "firmware"), c.getExternalFilesDir("firmware")).map { it.canonicalFile }
        fun flashLog(c: Context): FlashLog {
            val p = c.applicationContext.getSharedPreferences("firmware-flash", Context.MODE_PRIVATE)
            return FlashLog({ p.getString("log", null) }, { p.edit().putString("log", it).commit() })
        }

        /** The package that sits verified in the band's OTA file, or null. Set when an upload and its byte-for-byte read-back succeeded, cleared when the next upload starts and when the update command is sent. */
        class Verified(val sha256: String, val size: Int, val label: String, val at: Long)
        fun verified(c: Context): Verified? {
            val p = c.applicationContext.getSharedPreferences("firmware-flash", Context.MODE_PRIVATE)
            val sha = p.getString("verified_sha", null) ?: return null
            return Verified(sha, p.getInt("verified_size", 0), p.getString("verified_label", "") ?: "", p.getLong("verified_at", 0))
        }
        private fun setVerified(c: Context, v: Verified?) {
            val e = c.applicationContext.getSharedPreferences("firmware-flash", Context.MODE_PRIVATE).edit()
            if (v == null) e.remove("verified_sha").remove("verified_size").remove("verified_label").remove("verified_at")
            else e.putString("verified_sha", v.sha256).putInt("verified_size", v.size).putString("verified_label", v.label).putLong("verified_at", v.at)
            e.commit()
        }

        /** A file is flashable only from the app's own firmware folders (never an arbitrary path an intent names). */
        fun pathAllowed(c: Context, file: File): Boolean = runCatching { val f = file.canonicalFile; allowedDirs(c).any { f.parentFile == it } }.getOrDefault(false)

        fun start(c: Context, task: String, file: File, sha256: String, startUpdate: Boolean = true, firstInstallBand: String? = null) {
            require(firstInstallBand == null || !startUpdate) { "First installation requires the two-step UI flow." }
            val i = Intent(c, FirmwareFlashService::class.java).setAction(ACTION_FLASH).putExtra("task", task).putExtra("file", file.path)
                .putExtra("sha256", sha256).putExtra("confirm", "FLASH").putExtra("start_update", startUpdate)
            if (firstInstallBand != null) i.putExtra("first_install_band", firstInstallBand)
            c.startForegroundService(i)
        }

        /** Step two: the update command only; the service refuses unless [verified] holds a package (the sha256 is read from it, never from the caller). */
        fun startUpdateCommand(c: Context, task: String) {
            val v = verified(c) ?: throw IllegalStateException("no verified upload to install: upload and verify a package first")
            c.startForegroundService(Intent(c, FirmwareFlashService::class.java).setAction(ACTION_UPDATE).putExtra("task", task).putExtra("sha256", v.sha256).putExtra("confirm", "FLASH"))
        }

        fun startHashVerify(c: Context, task: String, sha256: String, size: Int, label: String) {
            c.startForegroundService(Intent(c, FirmwareFlashService::class.java).setAction(ACTION_HASH_VERIFY).putExtra("task", task).putExtra("sha256", sha256)
                .putExtra("size", size).putExtra("label", label))
        }

        fun stop(c: Context) { FirmwareJob.requestStop(); FirmwareJob.changed(); c.startService(Intent(c, FirmwareFlashService::class.java).setAction(ACTION_STOP)) }

        /** The checks that need the phone, from the phone. The user's confirmations are not asked here: the screen has them, and a flash is never started from the PC. */
        fun phoneInputs(c: Context, linkFree: Boolean = !BandLink.busy): FirmwareRequirements.Inputs {
            val battery = c.registerReceiver(null, android.content.IntentFilter(Intent.ACTION_BATTERY_CHANGED))
            val level = battery?.getIntExtra(BatteryManager.EXTRA_LEVEL, -1) ?: -1; val scale = battery?.getIntExtra(BatteryManager.EXTRA_SCALE, 100) ?: 100
            return FirmwareRequirements.Inputs(
                nearbyPermission = android.os.Build.VERSION.SDK_INT < 31 || c.checkSelfPermission(android.Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED,
                notificationPermission = android.os.Build.VERSION.SDK_INT < 33 || c.checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED,
                batteryOptimizationRemoved = c.getSystemService(PowerManager::class.java).isIgnoringBatteryOptimizations(c.packageName),
                bandBonded = runCatching { BandLink.bands(c).isNotEmpty() }.getOrDefault(false), linkFree = linkFree,
                phoneBatteryPercent = if (level >= 0 && scale > 0) level * 100 / scale else 0,
                packageValid = true, confirmedVersion = true, confirmedCharger = true, confirmedRisk = true, typedFlash = "FLASH",
                bandFreeBytes = BandStorageStore.latestSpace(c)?.first?.user?.free)
        }
    }

    private var lastNotify = 0L
    private var lastNotifyStage: FirmwareFlash.Stage? = null
    private val worker = Executors.newSingleThreadExecutor { Thread(it, "firmware-flash") }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            FirmwareJob.requestStop(); FirmwareJob.changed()
            if (!FirmwareJob.running.get()) stopSelf(startId)
            return START_NOT_STICKY
        }
        // Every start-foreground-service must reach startForeground soon, even for a request that is then refused.
        try { foreground("Firmware update starting", 0, true) } catch (e: Exception) {
            Log.w(TAG, "cannot run in the foreground: $e"); reject(intent, "the companion could not start its foreground service: ${e.message}"); stopSelf(startId); return START_NOT_STICKY
        }
        val task = intent?.getStringExtra("task")?.takeIf { TASK_ID.matches(it) }
        if (task == null) { if (!FirmwareJob.running.get()) { stopForeground(STOP_FOREGROUND_REMOVE); stopSelf(startId) }; return START_NOT_STICKY }
        if (intent.action == ACTION_HASH_VERIFY) { hashVerify(intent, task, startId); return START_NOT_STICKY }
        val updateOnly = intent.action == ACTION_UPDATE
        val firstInstallBand = intent.getStringExtra("first_install_band")
        val file = intent.getStringExtra("file")?.let { File(it) }; val sha = intent.getStringExtra("sha256")?.lowercase()
        val reason = when {
            intent.action != ACTION_FLASH && !updateOnly -> "unknown action"
            firstInstallBand != null && (updateOnly || intent.getBooleanExtra("start_update", true)) -> "first installation requires upload and verification before separate installation"
            intent.getStringExtra("confirm") != "FLASH" -> "the flash was not confirmed"
            sha == null || !Regex("[0-9a-f]{64}").matches(sha) -> "missing file or sha256"
            updateOnly && verified(this)?.sha256 != sha -> "that package is not the verified upload waiting on the band: upload and verify it first"
            !updateOnly && (file == null || !pathAllowed(this, file)) -> if (file == null) "missing file or sha256" else "the file must be in the companion's firmware folder"
            !FirmwareJob.running.compareAndSet(false, true) -> "a firmware flash is already running"
            else -> null
        }
        if (reason != null) { reject(intent, reason); if (!FirmwareJob.running.get()) { stopForeground(STOP_FOREGROUND_REMOVE); stopSelf(startId) }; return START_NOT_STICKY }
        FirmwareJob.reset(); FirmwareJob.task = task; FirmwareJob.stage = FirmwareFlash.Stage.VALIDATING; FirmwareJob.percent = 0; FirmwareJob.text = FirmwareFlash.Stage.VALIDATING.label
        BandInstallService.touch(this)
        val startUpdate = updateOnly || intent.getBooleanExtra("start_update", true)
        val now = System.currentTimeMillis()
        flashLog(this).put(FlashRecord(task, sha!!, 0, intent.getStringExtra("label").orEmpty(), startUpdate, FirmwareFlash.Stage.VALIDATING.name, FlashOutcome.RUNNING, "", now))
        BandInstallService.log(this).put(TaskRecord(task, "FLASH", TaskState.QUEUED, "", now))
        FirmwareJob.changed()
        worker.execute { run(task, file, sha, startUpdate, now, updateOnly, firstInstallBand) }
        return START_NOT_STICKY
    }

    private fun hashVerify(intent: Intent, task: String, startId: Int) {
        val sha = intent.getStringExtra("sha256")?.lowercase(); val size = intent.getIntExtra("size", 0); val label = intent.getStringExtra("label").orEmpty()
        if (sha == null || !Regex("[0-9a-f]{64}").matches(sha) || size <= 0) { reject(intent, "missing sha256 or size"); stopForeground(STOP_FOREGROUND_REMOVE); stopSelf(startId); return }
        if (!FirmwareJob.running.compareAndSet(false, true)) { reject(intent, "a firmware flash is already running"); return }
        FirmwareJob.reset(); FirmwareJob.task = task; FirmwareJob.stage = FirmwareFlash.Stage.VERIFYING; FirmwareJob.percent = 0; FirmwareJob.text = "Checking on the band"
        BandInstallService.touch(this)
        val now = System.currentTimeMillis()
        flashLog(this).put(FlashRecord(task, sha, size, label, false, FirmwareFlash.Stage.VERIFYING.name, FlashOutcome.RUNNING, "the band is hashing its copy", now))
        BandInstallService.log(this).put(TaskRecord(task, "FLASH", TaskState.QUEUED, "", now))
        FirmwareJob.changed()
        worker.execute { runHashVerify(task, sha, size, label, now) }
    }

    /** The Storage-manager route to [FirmwareFlash.Result.Verified]: digest and size must both match the package the companion uploaded. */
    private fun runHashVerify(task: String, sha: String, size: Int, label: String, started: Long) {
        val lock = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "fit3:firmware-flash")
        lock.acquire(WAKE_MS)
        var outcome = FlashOutcome.FAILED; var detail = ""
        try {
            val seq = BandStorageManager.Seq()
            val h = BandLink.use(this, 50 * 60_000L, who = "firmware-hash", idleMs = 50 * 60_000L) { files ->
                val pause = { ms: Long -> Thread.sleep(ms); BandLink.activity() }
                BandStorageManager.ping(files::read, files::write, pause, seq.next())
                BandStorageManager.hash(files::read, files::write, { Thread.sleep(it); BandLink.activity() }, BandFiles.OTA_PATH, seq.next())
            }
            val secs = h.elapsedMs / 1000.0
            val speed = if (h.elapsedMs > 0) " (%.1f s, %.0f KB/s)".format(secs, h.bytes / 1.024 / h.elapsedMs) else ""
            if (h.sha256 == sha && h.size == size.toLong() && h.bytes == h.size && h.eof) {
                outcome = FlashOutcome.VERIFIED; setVerified(this, Verified(sha, size, label, System.currentTimeMillis()))
                detail = "the band hashed its OTA file itself and it matches the uploaded package$speed; nothing is installed (the package waits in ${BandFiles.OTA_PATH})"
            } else detail = "the band's OTA file does not match the package: band ${h.sha256.take(16)}… ${h.bytes}/${h.size} bytes, expected ${sha.take(16)}… $size bytes. Upload it again."
        } catch (e: Throwable) {
            if (e is VirtualMachineError && e !is OutOfMemoryError) throw e
            detail = if (e is BandStorageManager.NotOpen) "The Storage manager is not open on the band. On the band, open the Storage manager app and keep it on screen, then tap Check package on band again." else e.message ?: e.javaClass.simpleName
        } finally {
            val finished = System.currentTimeMillis(); val ok = outcome == FlashOutcome.VERIFIED
            flashLog(this).put(FlashRecord(task, sha, size, label, false, FirmwareFlash.Stage.VERIFYING.name, outcome, detail, started, finished))
            BandInstallService.log(this).put(TaskRecord(task, "FLASH", if (ok) TaskState.DONE else TaskState.FAILED, detail, started, finished))
            Log.i(TAG, "$task -> $outcome: $detail")
            if (lock.isHeld) lock.release()
            FirmwareJob.task = null
            FirmwareJob.running.set(false); FirmwareJob.stage = null; FirmwareJob.reset(); FirmwareJob.text = detail; FirmwareJob.percent = if (ok) 100 else 0
            FirmwareJob.changed()
            runCatching { stopForeground(STOP_FOREGROUND_REMOVE) }
            postResult(outcome, detail)
            stopSelf()
        }
    }

    private fun reject(intent: Intent?, why: String) {
        Log.w(TAG, "refused: $why")
        val task = intent?.getStringExtra("task")?.takeIf { TASK_ID.matches(it) } ?: return
        val now = System.currentTimeMillis(); val log = BandInstallService.log(this)
        if (log.all().none { it.task == task }) log.put(TaskRecord(task, "FLASH", TaskState.REJECTED, why, now, now))
    }

    private fun run(task: String, file: File?, sha: String, startUpdate: Boolean, started: Long, updateOnly: Boolean = false, firstInstallBand: String? = null) {
        val flog = flashLog(this); val tasks = BandInstallService.log(this)
        val lock = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "fit3:firmware-flash")
        lock.acquire(WAKE_MS)
        var size = 0; var label = ""
        var stageName = FirmwareFlash.Stage.VALIDATING.name
        var commandStarted = false          // set inside the command session, just before the command is written
        var lastSaved = 0L
        fun save(outcome: FlashOutcome, detail: String, state: TaskState, finished: Long = 0) {
            flog.put(FlashRecord(task, sha, size, label, startUpdate, stageName, outcome, detail, started, finished))
            tasks.put(TaskRecord(task, "FLASH", state, detail, started, finished))
        }
        var outcome = FlashOutcome.FAILED; var detail = ""
        fun checkFirstInstallBand() {
            if (firstInstallBand != null && !FirmwareRequirements.isSoleBand(firstInstallBand, BandLink.bands(this).map { it.address }))
                throw IllegalStateException("The confirmed setup band is no longer the only paired Galaxy Fit3. Repeat the setup connection test.")
        }
        try {
            checkFirstInstallBand()
            tasks.put(TaskRecord(task, "FLASH", TaskState.RUNNING, "checking the package", started))
            val data: ByteArray?
            if (updateOnly) {
                val v = verified(this)?.takeIf { it.sha256 == sha } ?: throw IllegalStateException("no verified upload of this package is waiting on the band: nothing was sent")
                data = null; size = v.size; label = v.label
                val missing = FirmwareRequirements.missing(phoneInputs(this))
                if (missing.isNotEmpty()) throw IllegalStateException("not ready: " + missing.joinToString(" "))
                update(FirmwareFlash.Stage.STARTING, 0, 1)
                save(FlashOutcome.RUNNING, "sending the update command for the verified upload $label", TaskState.RUNNING)
            } else {
                val bytes = file?.takeIf { it.isFile && it.length() in 1..FirmwarePackage.MAX_SIZE }?.readBytes() ?: throw IllegalStateException("the package file is missing or not the size of a firmware package")
                update(FirmwareFlash.Stage.VALIDATING, 0, 1)
                val info = FirmwarePackage.validate(bytes) { done, total -> update(FirmwareFlash.Stage.VALIDATING, done, total) }
                if (info.sha256 != sha) throw IllegalStateException("the file hashes to ${info.sha256.take(16)}…, not the ${sha.take(16)}… that was announced: nothing was sent")
                data = bytes; size = bytes.size; label = info.known?.file ?: "unlisted package"
                val missing = FirmwareRequirements.uploadMissing(phoneInputs(this).copy(firstInstall = firstInstallBand != null))
                if (missing.isNotEmpty()) throw IllegalStateException("not ready: " + missing.joinToString(" "))
                setVerified(this, null)          // the upload below overwrites the band's OTA file: whatever was verified there before is gone
                save(FlashOutcome.RUNNING, "checked $label (${info.components} components)", TaskState.RUNNING)
            }
            val sessions = object : FirmwareFlash.Sessions {
                override fun <T> run(who: String, timeoutMs: Long, idleMs: Long, work: (BandFiles) -> T): T {
                    checkFirstInstallBand()
                    return BandLink.use(this@FirmwareFlashService, timeoutMs, who = who, idleMs = idleMs, work = work)
                }
            }
            val result = if (updateOnly) FirmwareFlash.sendUpdate(sessions, cancelled = { FirmwareJob.stopRequested.get() }, commit = FirmwareJob::commit, beforeCommand = { commandStarted = true; setVerified(this, null) },
                trace = { Log.i(TAG, it) }, stage = { st, done, total ->
                    stageName = st.name; update(st, done, total)
                    val now = System.currentTimeMillis()
                    if (st == FirmwareFlash.Stage.STARTING || now - lastSaved > 15_000) { lastSaved = now; save(FlashOutcome.RUNNING, progressText(st, done, total), TaskState.RUNNING) }
                })
            else FirmwareFlash.run(data!!, startUpdate, sessions, firstInstall = firstInstallBand != null, cancelled = { FirmwareJob.stopRequested.get() }, touch = BandLink::activity, commit = FirmwareJob::commit, beforeCommand = { commandStarted = true; setVerified(this, null) },
                trace = { Log.i(TAG, it) }, stage = { st, done, total ->
                    stageName = st.name; update(st, done, total)
                    val now = System.currentTimeMillis()
                    if (st == FirmwareFlash.Stage.STARTING || now - lastSaved > 15_000) { lastSaved = now; save(FlashOutcome.RUNNING, progressText(st, done, total), TaskState.RUNNING) }
                })
            when (result) {
                is FirmwareFlash.Result.Verified -> { outcome = FlashOutcome.VERIFIED; setVerified(this, Verified(sha, size, label, System.currentTimeMillis())); detail = "uploaded and read back identical; nothing is installed (the package waits in ${BandFiles.OTA_PATH})" }
                is FirmwareFlash.Result.UpdateStarted -> { outcome = FlashOutcome.UPDATE_SENT
                    detail = "update command sent (answer ${result.reply?.let { String(it, Charsets.ISO_8859_1).filter { c -> c.code in 0x20..0x7e } }?.ifEmpty { null } ?: "none: the band restarts first, this is normal"}). The band now restarts and installs: " +
                        "leave it alone on its charger for at least 10 minutes. Expect the setup screen afterwards (docs/firmware-flashing.md section 3 step 8)." }
            }
        } catch (e: FirmwareFlash.Cancelled) { outcome = FlashOutcome.CANCELLED; detail = e.message ?: "stopped"
        } catch (e: Throwable) {
            if (e is VirtualMachineError && e !is OutOfMemoryError) throw e
            outcome = FlashOutcome.FAILED
            val sending = commandStarted
            detail = (if (e is OutOfMemoryError) "not enough memory to hold the package" else e.message ?: e.javaClass.simpleName) + if (sending) ". The update command may have reached the band: leave it alone on its charger for at least 10 minutes before doing anything (docs/firmware-flashing.md section 3 step 7)."
                else ". Nothing was installed: the update command is sent only after an identical read-back. If later writes time out, restart the band, then flash again."
        } finally {
            val finished = System.currentTimeMillis()
            val ok = outcome == FlashOutcome.VERIFIED || outcome == FlashOutcome.UPDATE_SENT
            save(outcome, detail, if (ok) TaskState.DONE else TaskState.FAILED, finished)
            Log.i(TAG, "$task -> $outcome: $detail")
            if (outcome == FlashOutcome.UPDATE_SENT && file != null && file == stagedFile(this)) file.delete()      // the band holds the package now; the next flash is chosen afresh
            if (lock.isHeld) lock.release()
            FirmwareJob.task = null
            FirmwareJob.running.set(false); FirmwareJob.stage = null; FirmwareJob.reset(); FirmwareJob.text = detail; FirmwareJob.percent = if (ok) 100 else FirmwareJob.percent
            FirmwareJob.changed()
            runCatching { stopForeground(STOP_FOREGROUND_REMOVE) }
            postResult(outcome, detail)
            stopSelf()
        }
    }

    private fun progressText(st: FirmwareFlash.Stage, done: Int, total: Int): String {
        val pct = if (total > 0) (done.toLong() * 100 / total).toInt() else 0
        return when (st) {
            FirmwareFlash.Stage.UPLOADING -> "uploading $pct% (nothing is installed until the update command)"
            FirmwareFlash.Stage.VERIFYING -> "reading the file back $pct% (nothing is installed until the update command)"
            FirmwareFlash.Stage.STARTING -> "sending the update command: if the companion stops now the band may already be installing; leave it alone on its charger for 10 minutes"
            else -> st.label
        }
    }

    /** Each phase reports its own 0..100, including on the link and foreground notification. */
    private fun update(st: FirmwareFlash.Stage, done: Int, total: Int) {
        val pct = FirmwareRequirements.stagePercent(done, total)
        BandLink.reportProgress(pct)      // a no-op outside a link session (validating, the final stage)
        FirmwareJob.stage = st; FirmwareJob.percent = pct; FirmwareJob.text = "${st.label} ($pct %)"
        val now = android.os.SystemClock.elapsedRealtime()
        if (now - lastNotify >= 1_000 || pct == 100 || st != lastNotifyStage) { lastNotify = now; lastNotifyStage = st; runCatching { foreground(FirmwareJob.text, pct, false) } }
        FirmwareJob.changed()
    }

    private fun foreground(text: String, percent: Int, indeterminate: Boolean) {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, "Firmware update", NotificationManager.IMPORTANCE_LOW))
        val b = Notification.Builder(this, CHANNEL).setSmallIcon(R.drawable.ic_notification_band).setContentTitle("Fit 3 firmware update")
            .setContentText(text).setOngoing(true).setOnlyAlertOnce(true).setProgress(100, percent, indeterminate)
            // Its own request code: extras do not tell PendingIntents apart, so sharing BandLinkNotice's 0 made FLAG_UPDATE_CURRENT send the link notice's tap to Settings > Debug.
            .setContentIntent(PendingIntent.getActivity(this, 3, Intent(this, MainActivity::class.java).putExtra("tab", "band").addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP), PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT))
        if (FirmwareJob.stoppable || !FirmwareJob.running.get())
            b.addAction(Notification.Action.Builder(null, "Stop", PendingIntent.getService(this, 1, Intent(this, FirmwareFlashService::class.java).setAction(ACTION_STOP), PendingIntent.FLAG_IMMUTABLE)).build())
        if (android.os.Build.VERSION.SDK_INT >= 29) startForeground(NOTIFICATION, b.build(), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        else startForeground(NOTIFICATION, b.build())
    }

    private fun postResult(outcome: FlashOutcome, detail: String) {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(RESULT_CHANNEL, "Firmware update result", NotificationManager.IMPORTANCE_HIGH))
        val title = when (outcome) {
            FlashOutcome.UPDATE_SENT -> "Firmware update started: leave the band alone"
            FlashOutcome.VERIFIED -> "Firmware uploaded and verified (not installed)"
            FlashOutcome.CANCELLED -> "Firmware update stopped, nothing installed"
            else -> "Firmware update failed"
        }
        runCatching {
            nm.notify(RESULT_NOTIFICATION, Notification.Builder(this, RESULT_CHANNEL).setSmallIcon(R.drawable.ic_notification_band).setContentTitle(title)
                .setStyle(Notification.BigTextStyle().bigText(detail)).setContentText(detail.take(100)).setAutoCancel(true)
                .setContentIntent(PendingIntent.getActivity(this, 2, Intent(this, MainActivity::class.java).putExtra("tab", "band"), PendingIntent.FLAG_IMMUTABLE)).build())
        }
    }

    override fun onDestroy() { worker.shutdown(); super.onDestroy() }
}
