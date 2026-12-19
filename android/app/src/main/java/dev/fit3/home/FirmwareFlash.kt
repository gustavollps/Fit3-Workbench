package dev.fit3.home

import org.json.JSONArray
import org.json.JSONObject

/**
 * The firmware flash, step for step the PC's `f3_flash.py --upload --verify --start-update` (docs/firmware-flashing.md, section 3 step 6):
 * each stage in a session of its own with a pause between, the upload of 39,600-byte CRC-checked blocks to /user/ota/R390_WEB_FOTA.bin,
 * the size check, the byte-for-byte read-back, and only then the OTA command. A flash that is interrupted before the command installs nothing.
 * The band link is reached through [Sessions] so tests can run it on a mock band; the package is validated by [FirmwarePackage] before this runs.
 */
object FirmwareFlash {
    enum class Stage(val label: String) {
        VALIDATING("Checking the package"), UPLOADING("Uploading to the band"), VERIFYING("Reading the file back"), STARTING("Starting the update"), SENT("Update started")
    }

    /** Raised from a progress callback to stop; only honoured before the OTA command (the update cannot be cancelled once it starts). */
    class Cancelled : Exception("stopped before the update started; nothing was installed")

    /** One band session per call, like the PC's `session()`; [who] names the holder of the link, [timeoutMs] bounds the whole session, [idleMs] bounds silence. */
    interface Sessions { fun <T> run(who: String, timeoutMs: Long, idleMs: Long, work: (BandFiles) -> T): T }

    sealed class Result {
        /** Uploaded and read back identical; nothing installed (the PC's flow without --start-update). */
        object Verified : Result()
        /** The OTA command was sent; [reply] is the band's answer or null (it may restart first). */
        class UpdateStarted(val reply: ByteArray?) : Result()
    }

    const val UPLOAD_TIMEOUT_MS = 25 * 60_000L        // the PC's upload takes about 2 minutes
    const val VERIFY_TIMEOUT_MS = 50 * 60_000L        // the read-back takes about 17 minutes
    const val OTA_TIMEOUT_MS = 2 * 60_000L
    const val IDLE_MS = 3 * 60_000L                   // the PC waits at most 30 to 180 s for one answer
    const val SESSION_GAP_MS = 2_200L                 // f3_flash.py waits 2.2 s between sessions

    /**
     * Runs the flash on [data] (a package [FirmwarePackage.validate] accepted). [startUpdate] false stops after the verified read-back.
     * [cancelled] is polled on every block and between stages; [touch] marks band traffic for the link's idle watchdog. [commit] is asked once, after the last chance to stop: false means a stop won the race (nothing is sent),
     * true means the update command will be sent and can no longer be stopped. [beforeCommand] runs inside the command session just before the command goes out. Throws on any failure; the message says what is left on the band.
     */
    fun run(data: ByteArray, startUpdate: Boolean, sessions: Sessions, pause: (Long) -> Unit = { Thread.sleep(it) }, cancelled: () -> Boolean = { false },
            stage: (Stage, done: Int, total: Int) -> Unit = { _, _, _ -> }, trace: (String) -> Unit = {}, touch: () -> Unit = {},
            commit: () -> Boolean = { true }, beforeCommand: () -> Unit = {}, firstInstall: Boolean = false): Result {
        require(!firstInstall || !startUpdate) { "First installation requires separate installation after verification." }
        fun check() { if (cancelled()) throw Cancelled() }
        check()
        trace("upload ${data.size} bytes to ${BandFiles.OTA_PATH}")
        stage(Stage.UPLOADING, 0, data.size)
        sessions.run("Firmware upload", UPLOAD_TIMEOUT_MS, IDLE_MS) { f ->
            // A missing probe file (the band answers the open with a generic failure) is not a stop: the space was never probed on this band
            // (a reset band, or no Space probe or Music run since), so the upload continues with a warning. A malformed file, a reading with
            // too little space or a transport error still stops it.
            val raw = f.read(BandSpace.PATH, BandSpace.MAX)
            FirmwareRequirements.bandStorageProblem(raw)?.let { throw IllegalStateException(it) }
            if (raw == null) trace(if (firstInstall) "First installation: no storage measurement available; using the confirmed factory-reset assumption, not a measured value."
                else "Warning: the band has no storage file; the space was never probed on this band. Continuing without a measured free-space value.")
            check()
            f.write(BandFiles.OTA_PATH, data) { sent, total -> check(); touch(); stage(Stage.UPLOADING, sent, total) }
        }
        trace("uploaded; the band acknowledged every block")
        check(); pause(SESSION_GAP_MS)
        stage(Stage.VERIFYING, 0, data.size)
        sessions.run("Firmware check", VERIFY_TIMEOUT_MS, IDLE_MS) { f ->
            f.verifyIdentical(BandFiles.OTA_PATH, data) { done, total -> check(); touch(); stage(Stage.VERIFYING, done, total) }
        }
        trace("read back: the file on the band is identical to the package")
        if (!startUpdate) return Result.Verified
        check(); pause(SESSION_GAP_MS); check()
        // Point of no return: from here the update cannot be cancelled, so nothing below polls [cancelled].
        if (!commit()) throw Cancelled()
        stage(Stage.STARTING, 0, 1)
        trace("sending the OTA command")
        val reply = sessions.run("Firmware update start", OTA_TIMEOUT_MS, 0) { beforeCommand(); it.startOtaUpdate() }
        stage(Stage.SENT, 1, 1)
        trace("OTA command sent; answer ${reply?.joinToString("") { "%02x".format(it) } ?: "none"}")
        return Result.UpdateStarted(reply)
    }

    /**
     * The second half of a two-step flash: the package was uploaded and read back identical earlier ([run] with startUpdate false) and is still waiting in [BandFiles.OTA_PATH];
     * this sends only the OTA command. The caller has checked that the last upload on record is the verified one ([FirmwareFlashService]). [commit] and [beforeCommand] as in [run].
     */
    fun sendUpdate(sessions: Sessions, cancelled: () -> Boolean = { false }, stage: (Stage, done: Int, total: Int) -> Unit = { _, _, _ -> }, trace: (String) -> Unit = {},
                   commit: () -> Boolean = { true }, beforeCommand: () -> Unit = {}): Result.UpdateStarted {
        if (cancelled()) throw Cancelled()
        if (!commit()) throw Cancelled()
        stage(Stage.STARTING, 0, 1)
        trace("sending the OTA command (package verified earlier)")
        val reply = sessions.run("Firmware update start", OTA_TIMEOUT_MS, 0) { beforeCommand(); it.startOtaUpdate() }
        stage(Stage.SENT, 1, 1)
        trace("OTA command sent; answer ${reply?.joinToString("") { "%02x".format(it) } ?: "none"}")
        return Result.UpdateStarted(reply)
    }
}

/** What the user and the phone must have in place before a flash starts. Pure, so the same rule gates the screen, the service and the tests. */
object FirmwareRequirements {
    const val MIN_PHONE_BATTERY = 30
    const val MIN_BAND_FREE = 25L * 1024 * 1024

    fun matchesVerifiedSelection(selectedSha: String?, verifiedSha: String): Boolean = selectedSha == null || selectedSha == verifiedSha

    data class Inputs(
        val nearbyPermission: Boolean, val notificationPermission: Boolean, val batteryOptimizationRemoved: Boolean,
        val bandBonded: Boolean, val linkFree: Boolean, val phoneBatteryPercent: Int, val phoneCharging: Boolean,
        val packageValid: Boolean, val confirmedVersion: Boolean, val confirmedCharger: Boolean, val confirmedRisk: Boolean, val typedFlash: String,
        val bandFreeBytes: Long? = null,
        val firstInstall: Boolean = false,
    )

    // The phone cache is not keyed by device or reset; in first-install mode the
    // immediately preceding on-band read below is authoritative, not the old phone cache.
    fun uploadMissing(i: Inputs): List<String> = missing(i) + if (i.firstInstall) emptyList() else
        listOfNotNull(storageProblem(i.bandFreeBytes, false))

    /** First-install mode is valid only while the tested band is still the one and only bonded Galaxy Fit3. */
    fun isSoleBand(confirmed: String?, bonded: List<String>): Boolean = confirmed != null && bonded.singleOrNull() == confirmed

    private fun storageProblem(free: Long?, firstInstall: Boolean): String? = when {
        free == null && !firstInstall -> "Read band storage with Space probe before uploading."
        free != null && free < MIN_BAND_FREE -> "Band reports ${BandSpace.size(free)} free. Free at least 25 MiB and read Space probe again."
        else -> null
    }

    /** A missing file (null: only a generic file-open failure gives null) is not a problem, the space was never probed; a returned file must be valid and show enough space. */
    fun bandStorageProblem(raw: ByteArray?): String? {
        if (raw == null) return null
        val free = BandSpace.parse(raw)?.user?.free
            ?: return "Invalid band storage reading. Check the band before uploading."
        return storageProblem(free, false)
    }

    fun stagePercent(done: Int, total: Int): Int = if (total > 0) (done.toLong().coerceIn(0, total.toLong()) * 100 / total).toInt() else 0

    /** Everything still missing, in the order the screen shows it; empty = ready. */
    fun missing(i: Inputs): List<String> = buildList {
        if (!i.nearbyPermission) add("Allow \"Nearby devices\" for the companion.")
        if (!i.notificationPermission) add("Allow notifications, so the progress stays visible while the app is in the background.")
        if (!i.batteryOptimizationRemoved) add("Remove the companion's battery optimization (Android may otherwise stop the transfer midway).")
        if (!i.bandBonded) add("Pair the band with this phone first.")
        if (!i.linkFree) add("The band link is in use by another companion feature; stop it first.")
        if (!i.phoneCharging || i.phoneBatteryPercent < MIN_PHONE_BATTERY) add("Charge the phone: it must be charging and at least $MIN_PHONE_BATTERY %.")
        if (!i.packageValid) add("Choose a firmware package that passes the checks.")
        if (!i.confirmedVersion) add("Confirm the band runs exactly ${FirmwarePackage.VERSION}.")
        if (!i.confirmedCharger) add("Confirm the band is on its charger, at 50 % or more, next to the phone.")
        if (!i.confirmedRisk) add("Accept that an interrupted update can leave the band unbootable, with no way back except Samsung service.")
        if (i.typedFlash.trim() != "FLASH") add("Type FLASH to confirm.")
    }
}

enum class FlashOutcome { RUNNING, VERIFIED, UPDATE_SENT, FAILED, CANCELLED, INTERRUPTED }

/** One flash attempt, kept so the screen and `scripts/band-install status` can tell what happened after the app was closed. */
data class FlashRecord(val task: String, val sha256: String, val size: Int, val label: String, val startUpdate: Boolean, val stage: String, val outcome: FlashOutcome, val detail: String, val started: Long, val finished: Long = 0) {
    fun json(): JSONObject = JSONObject().put("task", task).put("sha256", sha256).put("size", size).put("label", label).put("startUpdate", startUpdate)
        .put("stage", stage).put("outcome", outcome.name).put("detail", detail).put("started", started).put("finished", finished)
    companion object {
        fun of(o: JSONObject) = FlashRecord(o.getString("task"), o.getString("sha256"), o.getInt("size"), o.optString("label"), o.optBoolean("startUpdate", true), o.optString("stage"),
            FlashOutcome.valueOf(o.getString("outcome")), o.optString("detail"), o.optLong("started"), o.optLong("finished"))
    }
}

/**
 * The flash history (newest first, five kept) as JSON through [load]/[save]. A record still RUNNING that this process is not running died with it:
 * it reads as INTERRUPTED, and if the OTA command may already have been sent the detail says so (the band may be installing).
 */
class FlashLog(private val load: () -> String?, private val save: (String) -> Unit, private val keep: Int = 5) {
    @Synchronized fun all(): List<FlashRecord> = runCatching { val a = JSONArray(load() ?: "[]"); (0 until a.length()).map { FlashRecord.of(a.getJSONObject(it)) } }.getOrDefault(emptyList())

    @Synchronized fun put(r: FlashRecord) { save(JSONArray((listOf(r) + all().filter { it.task != r.task }).take(keep).map { it.json() }).toString()) }

    @Synchronized fun latest(runningHere: Set<String>): FlashRecord? {
        val r = all().firstOrNull() ?: return null
        if (r.outcome != FlashOutcome.RUNNING || r.task in runningHere) return r
        val started = r.stage == FirmwareFlash.Stage.STARTING.name || r.stage == FirmwareFlash.Stage.SENT.name
        return r.copy(outcome = FlashOutcome.INTERRUPTED, detail = if (started)
            "The companion stopped while sending the update command. The band may be installing: leave it alone on its charger for at least 10 minutes, then see docs/firmware-flashing.md section 3 step 7."
        else "The companion stopped before the update started (phone restart or force stop). Nothing was installed. Restart the band if later writes fail, then flash again.")
    }
}
