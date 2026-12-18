package dev.fit3.home

import org.json.JSONArray
import org.json.JSONObject

/** A remote band request (scripts/band-install), already decoded and checked: nothing here touches the band until [perform]. */
data class BandRequest(val task: String, val action: String, val data: ByteArray? = null, val slot: Int? = null, val force: Boolean = false, val path: String? = null, val expectedHash: String? = null, val lib: String? = null) {
    companion object {
        val ACTIONS = setOf("LIST", "INSTALL", "INSTALL_PRIVATE", "PUBLISH_PRIVATE", "REMOVE", "TILES", "SHORTCUTS", "NOTICES", "READ", "STORAGE", "MAPTEST", "PUSH")
        private val TASK_ID = Regex("[A-Za-z0-9._-]{1,40}")

        /** Checks everything that can be checked without the band; throws IllegalArgumentException with a message fit to show. */
        fun of(task: String?, action: String?, data: ByteArray?, sha256: String?, slot: Int?, force: Boolean, path: String? = null, lib: String? = null): BandRequest {
            require(task != null && TASK_ID.matches(task)) { "missing or bad task id (1-40 of A-Z a-z 0-9 . _ -)" }
            require(action in ACTIONS) { "unknown action $action" }
            if (slot != null) require(slot in 0 until BandInstall.SLOTS) { "the slot must be 0..${BandInstall.SLOTS - 1}" }
            if (action == "REMOVE") require(slot != null) { "remove needs a slot" }
            if (action == "MAPTEST") require(slot == 0 && force) { "maptest requires explicit replacement of slot 0" }
            if (action == "READ") require(path != null && BandFileRead.allowed(path)) { "read needs a path under /user/ or ${BandFiles.READ_PREFIXES.joinToString()} (printable ASCII, up to 120 characters); any other path only in a read-any probe build" }
            if (action == "INSTALL_PRIVATE" || action == "PUBLISH_PRIVATE") {
                require(data == null) { "private action must not supply data" }
                require(path != null && Regex("[A-Za-z0-9_-][A-Za-z0-9_.-]{0,59}\\.f3x").matches(path)) { "bad private app filename" }
                require(sha256 != null && Regex("[0-9a-f]{64}").matches(sha256)) { "bad private app hash" }
            }
            if (action == "PUSH") {
                // The band path comes only from the BandLibs catalog entry for this id; slot, path and force have no meaning here.
                require(path == null && slot == null && !force) { "push takes only a library name" }
                BandLibs.check(lib, data)
                val got = BandInstall.sha256(data!!)
                require(got == sha256?.lowercase()) { "sha256 mismatch: received ${data.size} bytes hashing to $got" }
            }
            if (action == "INSTALL" || action == "TILES" || action == "SHORTCUTS") {
                require(data != null) { "missing data" }
                val got = BandInstall.sha256(data)
                require(got == sha256?.lowercase()) { "sha256 mismatch: received ${data.size} bytes hashing to $got" }
                try { when (action) { "INSTALL" -> F3x.parse(data); "TILES" -> BandInstall.decodeTilesCfg(data); else -> BandInstall.decodeShortcutsCfg(data) } }
                catch (e: Exception) { throw IllegalArgumentException(e.message) }
            }
            return BandRequest(task, action!!, data, slot, force, path, if (action == "INSTALL_PRIVATE" || action == "PUBLISH_PRIVATE") sha256 else null, if (action == "PUSH") lib else null)
        }
    }

    /** What the band work reports when it succeeds. Blocking; throws on any failure. */
    fun perform(files: BandFiles, save: (String, ByteArray) -> Unit = { _, _ -> }, progress: (Int) -> Unit = {}, pause: (Long) -> Unit = { Thread.sleep(it) },
                hint: List<BandInstall.Slot?>? = null, installed: (BandInstall.Installed) -> Unit = {}, pushed: (BandLibs.Record) -> Unit = {}): String {
        fun report(done: Int, total: Int) { if (total > 0) progress((done.toLong() * 100 / total).toInt().coerceIn(0, 99)) }
        val result = when (action) {
        "NOTICES" -> NoticeHistory.read(files, save)
        "READ" -> BandFileRead.read(files, path!!, save, ::report)
        "STORAGE" -> BandStorage.check(files, pause, ::report).render()
        "MAPTEST" -> SyntheticMap.send(files)
        "PUSH" -> BandLibs.push(files, lib!!, data!!, progress = { progress(it.coerceIn(0, 99)) }, onVerified = pushed)
        "LIST" -> BandInstall.describe(BandInstall.list(files, pause) { report(it, BandInstall.SLOTS) })
        "INSTALL" -> BandInstall.install(files, data!!, slot, force, pause, hint) { step ->
            // This path does not re-read the app table, unlike the UI install.
            val scanning = slot == null
            val maximum = InstallProgress.percent(InstallProgress.Step(InstallProgress.Phase.VERIFY, 1, 1), scanning)
            report(InstallProgress.percent(step, scanning), maximum)
        }.also(installed).let {
            "installed \"${it.name}\" in slot ${it.slot} (${it.size} bytes, read back identical)" +
                (it.replaced?.let { old -> if (old == it.name) "; updated the earlier copy" else "; replaced \"$old\"" } ?: "") +
                ". Reopen the hub, or leave the tile and come back, to load it."
        }
        "REMOVE" -> BandInstall.remove(files, slot!!).let { "slot $slot cleared" + (it?.name?.let { n -> " (was \"$n\")" } ?: "") }
        "SHORTCUTS" -> BandInstall.writeShortcutsCfg(files, data!!).let { c ->
            "shortcuts.cfg written and read back identical: " + c.withIndex().joinToString(", ") { (i, v) -> "cell $i ${if (v == 0xFF) "empty" else "slot $v"}" }
        }
        else -> BandInstall.writeTilesCfg(files, data!!).let { s ->
            "tiles.cfg written and read back identical: " + listOf("world clock", "together", "stress", "steps", "food").zip(s)
                .joinToString(", ") { (t, v) -> "$t ${when (v) { 0xFF -> "none"; 0xFE -> "original"; else -> "slot $v" }}" }
        }
        }
        if (action in setOf("READ", "STORAGE", "LIST", "INSTALL", "PUSH")) progress(100)
        return result
    }
}

enum class TaskState { QUEUED, RUNNING, DONE, FAILED, REJECTED, INTERRUPTED }

data class TaskRecord(val task: String, val action: String, val state: TaskState, val detail: String, val started: Long, val finished: Long = 0) {
    fun json(): JSONObject = JSONObject().put("task", task).put("action", action).put("state", state.name).put("detail", detail).put("started", started).put("finished", finished)
    /** First line key=value (what the script parses), then the detail. */
    fun text(): String = "task=$task state=${state.name} action=$action started=$started finished=$finished\n$detail"
    companion object {
        fun of(o: JSONObject) = TaskRecord(o.getString("task"), o.getString("action"), TaskState.valueOf(o.getString("state")), o.optString("detail"), o.optLong("started"), o.optLong("finished"))
    }
}

/**
 * The last few remote tasks, newest first, kept as JSON through [load]/[save] (SharedPreferences on the phone, committed synchronously)
 * so a status query works after the app restarted. A task still RUNNING that this process is not running died with an earlier process:
 * it reads as INTERRUPTED (a partly written slot is ignored by the hub: its CRC fails).
 */
class BandTaskLog(private val load: () -> String?, private val save: (String) -> Unit, private val keep: Int = 8) {
    @Synchronized fun all(): List<TaskRecord> = runCatching {
        val a = JSONArray(load() ?: "[]"); (0 until a.length()).map { TaskRecord.of(a.getJSONObject(it)) }
    }.getOrDefault(emptyList())

    @Synchronized fun put(r: TaskRecord) {
        val rest = all().filter { it.task != r.task }
        save(JSONArray((listOf(r) + rest).take(keep).map { it.json() }).toString())
    }

    /** The named task, or the newest when [task] is null; [activeHere] are the tasks this process has queued or is running. */
    @Synchronized fun status(task: String?, activeHere: Set<String>): TaskRecord? {
        val r = (if (task == null) all().firstOrNull() else all().firstOrNull { it.task == task }) ?: return null
        return if ((r.state == TaskState.RUNNING || r.state == TaskState.QUEUED) && r.task !in activeHere)
            r.copy(state = TaskState.INTERRUPTED, detail = r.detail.ifEmpty { "the companion stopped before the task finished (phone restart or force stop). If it was writing, the file may be empty or damaged; the hub and tiles ignore it. Run the same command again; if writes keep failing, restart the band." }) else r
    }
}

/**
 * The app's "PC connection" indicator. The phone cannot see the adb link itself, so "connected" means the PC contacted the companion
 * (the app opened by the script, a task or a status query) within [LIVE_MS] and has not said it ended; scripts/band-install asks every 2 s while it follows a task.
 */
object PcLink {
    const val LIVE_MS = 10_000L
    enum class Link { CONNECTED, IDLE, NEVER }
    /** [ended]: when the PC last said it was done (the script does on exit); a later contact starts a new session. */
    fun link(now: Long, lastContact: Long, ended: Long = 0): Link = when {
        lastContact <= 0 -> Link.NEVER
        ended >= lastContact -> Link.IDLE
        now - lastContact in 0..LIVE_MS -> Link.CONNECTED
        else -> Link.IDLE
    }
    /** The screen stays on while a task is queued or running, or while the PC is following one. */
    fun keepScreenOn(now: Long, lastContact: Long, ended: Long, taskActive: Boolean) = taskActive || link(now, lastContact, ended) == Link.CONNECTED
}
