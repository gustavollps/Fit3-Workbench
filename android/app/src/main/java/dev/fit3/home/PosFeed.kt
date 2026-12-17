package dev.fit3.home

import dev.fit3.home.map.*
import kotlin.math.roundToInt
import kotlin.math.ceil

/** Where the feed gets positions: returns the newest fix not yet taken, or null. */
fun interface FixSource { fun take(nowMs: Long): Fix? }

/** Latest-wins hand-over from the location callback thread to the feed loop. */
class LatestFix : FixSource {
    private var fix: Fix? = null
    @Synchronized fun offer(f: Fix) { fix = f }
    @Synchronized override fun take(nowMs: Long): Fix? = fix.also { fix = null }
}

/** Simulated walk along [route] at [speedMps] starting at the first [take]; ends standing on the last point. Same code path as GPS fixes. */
class ReplaySource(route: List<LatLon>, private val speedMps: Double = 1.4, private val accuracyM: Double = 5.0) : FixSource {
    private val frame = LocalFrame(route.first())
    private val pts = route.map { frame.toLocal(it) }
    private val cum = DoubleArray(pts.size).also { for (i in 1 until pts.size) it[i] = it[i - 1] + Geo.dist(pts[i - 1], pts[i]) }
    val totalM = cum.last()
    private var t0: Long? = null

    fun at(distM: Double): Fix {
        val d = distM.coerceIn(0.0, totalM)
        var i = 1; while (i < pts.size - 1 && cum[i] < d) i++
        val seg = cum[i] - cum[i - 1]; val t = if (seg <= 0.0) 0.0 else (d - cum[i - 1]) / seg
        val p = Pt(pts[i - 1].x + (pts[i].x - pts[i - 1].x) * t, pts[i - 1].y + (pts[i].y - pts[i - 1].y) * t)
        val ll = frame.toLatLon(p)
        return Fix(ll.lat, ll.lon, accuracyM)
    }
    override fun take(nowMs: Long): Fix { val s = t0 ?: nowMs.also { t0 = it }; return at((nowMs - s) / 1000.0 * speedMps) }
}

/** The band file defines the coordinate frame. Route progress is safe only when the
 * phone's route belongs to the exact file that was read back from the band. */
data class FeedMap(val origin: LatLon, val route: List<LatLon>?, val mapCrc: Long? = null) {
    companion object {
        fun fromBand(bytes: ByteArray, localBytes: ByteArray?, route: List<LatLon>?): FeedMap {
            require(bytes.size <= MapFile.BUDGET_BYTES) { "Band map exceeds the size limit" }
            val map = MapFile.decode(bytes)
            val origin = LatLon(map.originLatE7 / 1e7, map.originLonE7 / 1e7)
            require(origin.lat in -90.0..90.0 && origin.lon in -180.0..180.0) { "Invalid band map origin" }
            val matchingRoute = route?.takeIf { it.size >= 2 && map.routePointCount >= 2 && localBytes?.contentEquals(bytes) == true }
            return FeedMap(origin, matchingRoute)
        }
    }
}

/**
 * The live position feed: once per period takes the newest fix, computes the route progress and rewrites [MapPos.PATH] through one held band session.
 * Approximate fixes are sent with their accuracy radius; route progress requires a precise fix. A slow write skips cycles instead of queueing. Everything time-related is injected for tests.
 */
class PosFeed(route: List<LatLon>, private val source: FixSource, private val clock: () -> Long = { System.nanoTime() / 1_000_000 },
              private val pause: (Long) -> Unit = { Thread.sleep(it) }, private val cancelled: () -> Boolean = { false },
              private val onStatus: (Status) -> Unit = {}, private val periodMs: Long = 1000, private val backoffMs: List<Long> = listOf(2000, 4000, 8000, 15000, 30000),
              /** The map app's settings: written at the start of every session and again whenever they change (null = none). */
              private val config: () -> MapCfg? = { null },
              /** Called with the session between complete file operations (never mid-transfer): lets other short band writes run inside this session. */
              private val between: (BandFiles) -> Unit = {},
              /** What the band should be told about GPS acquisition now: (has a usable fix, ms since the feed started) -> state; IDLE writes nothing (replay, tests). */
              private val gpsCheck: (Boolean, Long) -> Pair<GpsStatus.State, GpsStatus.Reason> = { _, _ -> GpsStatus.State.IDLE to GpsStatus.Reason.NONE },
              /** Reconcile settings once when a production feed session connects. */
              private val syncConfig: ((BandFiles) -> Unit)? = null,
              /** Resolve the map actually on the band once per connection, before sending positions. */
              private val mapForSession: ((BandFiles) -> FeedMap)? = null,
              /** Active selection is polled within the same held session; null suppresses position writes. */
              private val mapForTick: ((BandFiles) -> FeedMap?)? = null,
              /** The route the band last got from a map hold: once it is for the map being fed, progress is measured along it instead of the map's own route. */
              private val foundRoute: () -> FoundRoute? = { null }) {
    enum class State { CONNECTING, WAITING_FIX, SENDING, RECONNECTING, STOPPED }
    /** [accuracyM] of the last fix, [seq] of the last record written (0 = none yet), [error] the last failure (kept until the next successful write), [retryInS] only when reconnecting. */
    data class Status(val state: State, val accuracyM: Double? = null, val rejected: Boolean = false, val seq: Int = 0, val percent: Int? = null,
                      val remainingM: Long? = null, val offRouteM: Double? = null, val error: String? = null, val retryInS: Int = 0)

    private var progress = route.takeIf { it.size >= 2 }?.let(::RouteProgress)
    private var frame = route.firstOrNull()?.let(::LocalFrame)
    private var feedMap: FeedMap? = null
    private var usedFound: Long = 0
    private var seq = 0
    private var lastGood: MapPos? = null
    private var status = Status(State.CONNECTING)
    private val startedAt = clock()
    private var gpsSent: Pair<GpsStatus.State, GpsStatus.Reason>? = null    // what the band was last told (null = this session has told it nothing yet)
    private var gpsAt = 0L
    val lastStatus: Status get() = status
    /** Successful writes since creation; supervise uses it to reset the backoff after a session that worked. */
    var writes = 0; private set

    private fun emit(s: Status) { status = s; onStatus(s) }
    private fun sleepSliced(ms: Long) { val end = clock() + ms; while (!cancelled()) { val left = end - clock(); if (left <= 0) break; pause(minOf(left, 100)) } }

    /** Tells the band about GPS acquisition: at once when the state changes, then every [GpsStatus.HEARTBEAT_MS] while not IDLE; a return to IDLE is written once. */
    private fun reportGps(files: BandFiles) {
        val now = clock()
        val cur = gpsCheck(lastGood != null, now - startedAt)
        val sent = gpsSent
        val idle = cur.first == GpsStatus.State.IDLE
        val due = if (sent == null) !idle else cur != sent || (!idle && now - gpsAt >= GpsStatus.HEARTBEAT_MS)
        if (!due) return
        files.write(GpsStatus.PATH, GpsStatus(GpsStatus.nextSequence(), cur.first, cur.second).encode())
        gpsSent = cur; gpsAt = now
    }

    /** One session's loop; returns when cancelled, throws on a band error. */
    fun session(files: BandFiles) {
        mapForSession?.invoke(files)?.let { map -> frame = LocalFrame(map.origin); progress = map.route?.let(::RouteProgress) }
        if (frame == null && mapForTick == null) throw IllegalStateException("No map on band; send a map first.")
        emit(status.copy(state = if (lastGood == null) State.WAITING_FIX else State.SENDING))
        var next = clock()
        var sentCfg: MapCfg? = null
        syncConfig?.invoke(files)
        gpsSent = null
        while (!cancelled()) {
            between(files)
            if (mapForTick != null) {
                val selected = mapForTick.invoke(files)
                if (selected == null) { feedMap = null; frame = null; progress = null }       // no active map: nothing is written (the route-start frame is not the band map's origin)
                else if (selected != feedMap) {
                    feedMap = selected; frame = selected?.let { LocalFrame(it.origin) }; progress = selected?.route?.let(::RouteProgress)
                    lastGood = null; usedFound = 0
                }
            }
            run {
                val fr = foundRoute()?.takeIf { feedMap != null && it.mapCrc == feedMap?.mapCrc && it.route.size >= 2 }
                val v = fr?.version ?: 0L
                if (v != usedFound) { usedFound = v; progress = (fr?.route ?: feedMap?.route)?.takeIf { it.size >= 2 }?.let(::RouteProgress) }
            }
            val c = if (syncConfig == null) config() else null
            if (c != null && c != sentCfg) { files.write(MapCfg.PATH, c.encode()); sentCfg = c }
            val fix = source.take(clock())
            if (fix != null && frame != null) cycle(files, fix)
            reportGps(files)
            next += periodMs
            val now = clock()
            if (next <= now) next += ((now - next) / periodMs + 1) * periodMs   // a slow write skips cycles, never queues
            while (!cancelled() && clock() < next) { pause(minOf(next - clock(), 100)); between(files) }
        }
    }

    private fun cycle(files: BandFiles, fix: Fix) {
        // Accuracy gates route matching, never the position marker. Invalid coordinates must not reach the wire.
        if (!fix.lat.isFinite() || fix.lat !in -90.0..90.0 || !fix.lon.isFinite() || fix.lon !in -180.0..180.0 ||
            !fix.accuracyM.isFinite() || fix.accuracyM < 0) return
        val p = progress?.update(fix)
        val l = frame!!.toLocal(LatLon(fix.lat, fix.lon))
        val rec = MapPos(seq + 1, (l.x * 16).roundToInt(), (l.y * 16).roundToInt(),
            p?.percent, p?.remainingM?.roundToInt()?.toLong()?.coerceAtLeast(0),
            ceil(fix.accuracyM).toInt().coerceIn(1, 65535), feedMap?.mapCrc)
        files.write(MapPos.PATH, rec.encode())
        seq++; writes++; lastGood = rec
        emit(Status(State.SENDING, fix.accuracyM, false, seq, rec.percent, rec.remainingM, p?.offRouteM))
    }

    /**
     * Keeps a session alive until cancelled: [open] runs the given body inside one band session (BandLink.use). Any failure ends the session, is reported,
     * and is retried after a growing pause (reset once a session wrote something).
     */
    fun supervise(open: ((BandFiles) -> Unit) -> Unit) {
        var attempt = 0
        var yielding = false
        while (!cancelled()) {
            val before = writes
            try {
                emit(status.copy(state = if (lastGood == null) State.CONNECTING else State.RECONNECTING, retryInS = 0))
                open { yielding = false; session(it) }
            } catch (_: LinkGate.Yield) {
                // Another operation needs its own session. Locations continue collecting;
                // reconnect immediately after it releases the link, without error backoff.
                attempt = 0
                yielding = true
            } catch (e: Exception) {
                if (cancelled()) break
                if (yielding && e is LinkException && e.kind == SyncError.BAND_BUSY) {
                    // A longer operation still owns the link. Remain cancellable and retry
                    // promptly without presenting ordinary contention as a GPS failure.
                    sleepSliced(250)
                    continue
                }
                if (writes > before) attempt = 0
                val wait = backoffMs[minOf(attempt, backoffMs.size - 1)]; attempt++
                emit(status.copy(state = State.RECONNECTING, error = e.message ?: e.javaClass.simpleName, retryInS = ((wait + 999) / 1000).toInt()))
                sleepSliced(wait)
            }
        }
        emit(status.copy(state = State.STOPPED, retryInS = 0))
    }
}
