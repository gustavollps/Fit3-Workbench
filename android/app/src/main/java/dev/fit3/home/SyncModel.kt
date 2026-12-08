package dev.fit3.home

import java.io.IOException

/** Why a sync failed. The names are part of the service protocol (the "error" string of an ERROR message). */
enum class SyncError { BLUETOOTH_OFF, PERMISSION, BAND_UNREACHABLE, PHONE_LOCKED, DENIED, BAND_ERROR, TIMEOUT, BAND_BUSY }

/** A failure of the band link with a known cause. */
class LinkException(val kind: SyncError, message: String) : BandFiles.BandException(message)

enum class SyncPhase { SYNCING, DONE, ERROR }

/** What the service tells a client and what the app shows. [marked] and [sent] count only for DONE, [error] only for ERROR. */
data class SyncStatus(val state: SyncPhase, val marked: Int = 0, val sent: Int = 0, val error: SyncError? = null, val message: String = "") {
    companion object {
        val SYNCING = SyncStatus(SyncPhase.SYNCING)
        fun done(marked: Int, sent: Int, message: String) = SyncStatus(SyncPhase.DONE, marked = marked, sent = sent, message = message)
        fun error(error: SyncError, message: String) = SyncStatus(SyncPhase.ERROR, error = error, message = message)
    }
}

object SyncErrors {
    /** Maps whatever a sync run threw to the protocol's error codes. */
    fun classify(e: Throwable): SyncStatus = when (e) {
        is LinkException -> SyncStatus.error(e.kind, e.message ?: e.kind.name)
        is SourceException -> SyncStatus.error(e.kind, e.message ?: e.kind.name)
        is SecurityException -> SyncStatus.error(SyncError.PERMISSION, "Allow Nearby devices for this app.")
        is IOException -> SyncStatus.error(SyncError.BAND_ERROR, e.message ?: "Band transfer failed.")
        else -> SyncStatus.error(SyncError.BAND_ERROR, "${e.javaClass.simpleName}: ${e.message}")
    }
}

/**
 * Pure bookkeeping of "one sync at a time": a request while one runs waits for exactly one more run, however many arrive.
 * Clients that asked get the final result of the run that started after their request (one DONE or ERROR each).
 */
class SyncCoordinator<C> {
    enum class Start { STARTED, QUEUED }
    class Outcome<C>(val again: Boolean, val recipients: List<C>)
    private class Entry<C>(val client: C, var queued: Boolean)

    private var running = false
    private var pending = false
    private val waiting = ArrayList<Entry<C>>()

    @Synchronized fun isRunning() = running

    /** [client] may be null (the app's own button). STARTED means the caller must now run [drive]. */
    @Synchronized fun request(client: C?): Start {
        if (!running) { running = true; if (client != null) waiting += Entry(client, false); return Start.STARTED }
        pending = true
        if (client != null) waiting += Entry(client, true)
        return Start.QUEUED
    }

    /** A run ended. Returns who gets its result and whether to run once more. */
    @Synchronized fun finish(): Outcome<C> {
        if (pending) {
            pending = false
            val now = waiting.filter { !it.queued }.map { it.client }
            waiting.removeAll { !it.queued }
            waiting.forEach { it.queued = false }
            return Outcome(true, now)
        }
        val all = waiting.map { it.client }; waiting.clear(); running = false
        return Outcome(false, all)
    }

    /**
     * Runs [work] until no request is waiting. [publish] gets SYNCING at each start and exactly one DONE or ERROR per run,
     * with the clients that are owed that result. A throw from [work] becomes an ERROR.
     */
    fun drive(work: () -> SyncStatus, publish: (SyncStatus, List<C>) -> Unit) {
        publish(SyncStatus.SYNCING, emptyList())
        while (true) {
            val result = try { work() } catch (e: Throwable) { SyncErrors.classify(e) }
            val outcome = finish()
            publish(result, outcome.recipients)
            if (!outcome.again) return
            publish(SyncStatus.SYNCING, emptyList())
        }
    }
}
