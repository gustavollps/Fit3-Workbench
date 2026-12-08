package dev.fit3.home

import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.app.job.JobWorkItem
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.os.SystemClock
import dev.fit3.home.map.*
import java.util.concurrent.atomic.AtomicBoolean

/** The route last delivered to the band, kept for the position feed (a new one replaces it; the feed's start clears it: the band forgets it when its Map app reopens). */
object FoundRoutes {
    @Volatile var current: FoundRoute? = null; private set
    private var n = 0L
    @Synchronized fun set(crc: Long, route: List<LatLon>) { current = FoundRoute(crc, route, ++n) }
    fun clear() { current = null }
}

/** The newest fix the position feed took, with the time it was taken (boot-relative): the start of a route request. */
object LastFix {
    const val MAX_AGE_MS = 60_000L
    @Volatile private var fix: Fix? = null
    @Volatile private var at = 0L
    fun set(f: Fix, nowMs: Long = SystemClock.elapsedRealtime()) { fix = f; at = nowMs }
    fun recent(nowMs: Long = SystemClock.elapsedRealtime()): LatLon? = fix?.takeIf { nowMs - at in 0..MAX_AGE_MS }?.let { LatLon(it.lat, it.lon) }
    fun clear() { fix = null }
}

/**
 * Receives "GO ..." replies from the band's Map app (docs/map-app.md, "Click and hold route finding"): strict parse, one admitted job, 15 s freshness,
 * then a job (network needed) that finds the route and answers through [RouteStatus]. A malformed request is answered with BAD_REQUEST at once.
 */
object RouteRequests {
    val admission = RouteAdmission { SystemClock.elapsedRealtime() }
    private const val JOB_ID = 124

    fun handle(context: Context, text: String) {
        val req = RouteRequest.parse(text)
        if (req == null) { RouteStatusWriter.send(context, RouteOutcome.BAD_REQUEST); return }
        val (verdict, stamp) = admission.claim(text)
        when (verdict) {
            RouteAdmission.Verdict.DUPLICATE -> return
            RouteAdmission.Verdict.BUSY -> { RouteStatusWriter.send(context, RouteOutcome.EXPIRED); return }
            RouteAdmission.Verdict.ADMIT -> {}
        }
        val job = JobInfo.Builder(JOB_ID, ComponentName(context, RouteFindJob::class.java)).setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY).build()
        val item = JobWorkItem(Intent().putExtra("text", text).putExtra("issued", stamp!!))
        val queued = runCatching { context.getSystemService(JobScheduler::class.java).enqueue(job, item) }.getOrDefault(JobScheduler.RESULT_FAILURE)
        if (queued != JobScheduler.RESULT_SUCCESS) { admission.release(); RouteStatusWriter.send(context, RouteOutcome.EXPIRED) }
    }

    /** The production finder: the map library by CRC, the feed's fix, the configured router with OpenStreetMap as the fallback. */
    fun finder(app: Context, stamp: Long): RouteFinder {
        val settings = RouteSettings(app)
        val routers = ArrayList<(LatLon, LatLon, TravelMode) -> List<LatLon>>()
        fun add(p: RoutingProvider) { val m = MapsImport(HttpLinkClient(), if (p == RoutingProvider.GOOGLE) settings.routesKey() else "", provider = p); routers += m::routeBetween }
        add(settings.provider)
        if (settings.provider == RoutingProvider.GOOGLE) add(RoutingProvider.OPENSTREETMAP)
        return RouteFinder(
            findMap = { crc -> MapLibrary(app).findByCrc(crc) },
            start = { LastFix.recent() },
            routers = routers,
            store = OverlayStore { bytes ->
                BandLink.use(app, timeoutMs = 30_000, lockWaitMs = 5_000, who = "Route overlay", viaHolder = true, key = RouteOverlay.PATH) {
                    it.write(RouteOverlay.PATH, bytes); it.read(RouteOverlay.PATH, RouteOverlay.MAX_BYTES + 1)
                }
            },
            fresh = { admission.fresh(stamp) },
            onFound = FoundRoutes::set)
    }
}

/** Writes the answer to the band's status file; the sequence is the one the overlay of this answer carries (see [next]). Best effort, one writer thread. */
object RouteStatusWriter {
    private const val PREFS = "route-status"
    private val writer = java.util.concurrent.Executors.newSingleThreadExecutor { r -> Thread(r, "route-status").apply { isDaemon = true } }
    @Synchronized fun peek(context: Context): Int = RouteStatus.nextSeq(context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getInt("seq", 0))
    @Synchronized private fun commit(context: Context, seq: Int) { context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putInt("seq", seq).commit() }
    fun send(context: Context, outcome: RouteOutcome, seq: Int? = null) {
        val app = context.applicationContext
        val s = seq ?: peek(app)
        commit(app, s)
        val data = RouteStatus.encode(s, outcome)
        runCatching { writer.execute {
            runCatching { BandLink.use(app, timeoutMs = 20_000, lockWaitMs = 3_000, who = "Route status", viaHolder = true, key = RouteStatus.PATH) { it.write(RouteStatus.PATH, data) } }
                .onFailure { android.util.Log.w("RouteStatus", "status not delivered: ${it.message}") }
        } }
    }
}

class RouteFindJob : JobService() {
    private val stopped = AtomicBoolean(false)
    private companion object { val worker: java.util.concurrent.ExecutorService = java.util.concurrent.Executors.newSingleThreadExecutor { r -> Thread(r, "route-find").apply { isDaemon = true } } }   // not the commands' worker: a slow router must not hold a scene command
    override fun onStartJob(params: JobParameters): Boolean {
        val stop = AtomicBoolean(false); stopped.set(false)
        try { worker.submit {
            try {
                while (!stop.get() && !stopped.get()) {
                    val item = params.dequeueWork() ?: break
                    val text = item.intent.getStringExtra("text"); val stamp = item.intent.getLongExtra("issued", -1)
                    val req = RouteRequest.parse(text)
                    val seq = RouteStatusWriter.peek(this)
                    val outcome = if (req == null || stamp < 0) RouteOutcome.BAD_REQUEST else try { RouteRequests.finder(this, stamp).run(req, seq) } catch (e: Exception) { RouteOutcome.BAD_ANSWER }
                    RouteStatusWriter.send(this, outcome, seq)
                    RouteRequests.admission.release()
                    params.completeWork(item)
                }
            } catch (_: Exception) { RouteRequests.admission.release() }
            finally { jobFinished(params, false) }
        } } catch (_: java.util.concurrent.RejectedExecutionException) { RouteRequests.admission.release(); return false }
        return true
    }
    override fun onStopJob(params: JobParameters): Boolean { stopped.set(true); RouteRequests.admission.release(); return false }
}
