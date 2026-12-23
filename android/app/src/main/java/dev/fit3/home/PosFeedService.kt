package dev.fit3.home

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.location.Location
import android.location.LocationListener
import android.location.LocationManager
import dev.fit3.home.map.GpsStatus
import dev.fit3.home.map.MapCfg
import android.os.Bundle
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.os.SystemClock
import dev.fit3.home.map.Fix
import java.util.concurrent.CopyOnWriteArrayList

/** Process-wide state of the live position feed, for the Map tab. Listeners run on arbitrary threads. */
object PosFeedJob {
    @Volatile var running = false; private set
    @Volatile var replay = false; private set
    @Volatile var status: PosFeed.Status? = null; private set
    /** Set for conditions the status cannot carry (GPS off, no permission). */
    @Volatile var notice = ""; private set
    @Volatile var cancel = false; private set
    val listeners = CopyOnWriteArrayList<() -> Unit>()
    internal fun update(running: Boolean, replay: Boolean = this.replay, status: PosFeed.Status? = this.status, notice: String = this.notice, cancel: Boolean = this.cancel) {
        this.running = running; this.replay = replay; this.status = status; this.notice = notice; this.cancel = cancel
        listeners.forEach { runCatching { it() } }
    }
    fun requestStop(ctx: Context) { update(running, cancel = true); ctx.startService(Intent(ctx, PosFeedService::class.java).setAction(PosFeedService.ACTION_STOP)) }
}

/**
 * Foreground service (connectedDevice, plus location unless replaying) that feeds the band's map app: fixes from platform fused, network and GPS providers
 * (no Play Services), [PosFeed] writing the map position file ([dev.fit3.home.map.MapPos]) through one held band session. A partial wake lock keeps the CPU running with the screen off.
 */
class PosFeedService : Service() {
    companion object {
        const val ACTION_START = "dev.fit3.home.action.POS_FEED_START"
        const val ACTION_STOP = "dev.fit3.home.action.POS_FEED_STOP"
        const val EXTRA_REPLAY = "replay"
        const val EXTRA_BAND_REQUEST = "band_request"
        private const val LINK_TIMEOUT_MS = 2 * 60 * 60 * 1000L   // the watchdog bounds one band session; the supervisor reconnects after it
        private const val LOCK_WAIT_MS = 5_000L
        private const val FORCE_STOP_MS = 4_000L   // after a stop request the feed thread gets this long to unwind before its band session is aborted
        private const val TICK_MS = 5_000L
        private const val WHO = BandLink.GPS_HOLDER

        fun start(ctx: Context, replay: Boolean, bandRequest: Boolean = false) {
            ctx.startForegroundService(Intent(ctx, PosFeedService::class.java).setAction(ACTION_START).putExtra(EXTRA_REPLAY, replay).putExtra(EXTRA_BAND_REQUEST, bandRequest))
        }
    }

    private var wake: PowerManager.WakeLock? = null
    private var locations: LocationManager? = null
    private var selection = LocationSelection()
    private var feeder: LocationFeeder? = null
    private val main = android.os.Handler(Looper.getMainLooper())
    private val tick = object : Runnable { override fun run() { feeder?.tick(); if (feeder != null) main.postDelayed(this, TICK_MS) } }
    /** A stop that the feed thread did not complete in time (stuck in a band connect or write): end its session and release everything. */
    private val forceStop = Runnable {
        if (PosFeedJob.cancel) {
            BandLink.abort(WHO)
            stopLocation()
            wake?.let { if (it.isHeld) it.release() }
            if (PosFeedJob.running) { NoticeRecovery.stopGps(this, cancel = false); GpsRequest.ackStop(this) }
            stopSelf()
        }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            PosFeedJob.update(PosFeedJob.running, cancel = true)
            stopLocation()   // at once: never waits for the feed thread, which may be blocked in a band connect or write
            if (!PosFeedJob.running) stopSelf() else main.postDelayed(forceStop, FORCE_STOP_MS)
            return START_NOT_STICKY
        }
        val replay = intent?.getBooleanExtra(EXTRA_REPLAY, false) ?: false
        GpsDiagnostics.begin(this, replay)
        try { foreground(replay) } catch (e: Exception) { PosFeedJob.update(false, replay, null, "Cannot run in the foreground: ${e.message}"); stopSelf(); return START_NOT_STICKY }
        if (intent?.getBooleanExtra(EXTRA_BAND_REQUEST, false) == true && GpsRequest.consumeBandStart()) {
            if (!PosFeedJob.running) stopSelf()
            return START_NOT_STICKY
        }
        if (PosFeedJob.running) {
            NoticeRecovery.reconcile(this)
            return START_NOT_STICKY
        }
        // Battery "Restricted" may stop a feed that runs with the app closed: say so once (notification, plus the pop-up while the app is on screen).
        if (!replay) PermissionPrompt.ask(this, AppPermissions.Need.RESTRICTED, R.string.perm_notice_restricted, PermissionPrompt.Source.REPEAT)
        val store = MapStore(this)
        val route = store.route()
        if (replay && route == null) { PosFeedJob.update(false, replay, null, getString(R.string.pos_feed_need_route)); stopSelf(); return START_NOT_STICKY }
        FoundRoutes.clear()
        val feed: PosFeed; val latest = LatestFix()
        val source: FixSource = if (replay) ReplaySource(route!!) else latest
        var selected: MapSlots.Active? = null
        var selectedMap: FeedMap? = null
        feed = PosFeed(route.orEmpty(), source, cancelled = { PosFeedJob.cancel }, onStatus = { PosFeedJob.update(true, status = it) },
            syncConfig = { try { MapStore(this).syncConfig(it) } catch (_: MapSettingsInvalidException) { /* A partial settings write must not stop GPS. */ } }, between = BandLink::drainPending, foundRoute = { FoundRoutes.current },
            gpsCheck = if (replay) { _, _ -> GpsStatus.State.IDLE to GpsStatus.Reason.NONE } else { hasFix, elapsed -> gpsCheck(hasFix, elapsed) },
            mapForTick = { files ->
                val active = MapSlots.active(files.read(MapSlots.ACTIVE_PATH, 12))
                if (active == null) { selected = null; selectedMap = null; null }
                else {
                    if (active != selected) {
                        val bytes = files.read(MapSlots.maps[active.slot], dev.fit3.home.map.MapFile.BUDGET_BYTES)
                            ?: throw IllegalStateException("Selected band map is unavailable")
                        if (MapSlots.crc(bytes) != active.crc) throw IllegalStateException("Selected band map changed; reopen it on the band")
                        val savedRoute = MapLibrary(this).findRoute(bytes)
                        selectedMap = FeedMap.fromBand(bytes, bytes, savedRoute).copy(mapCrc = active.crc)
                        selected = active
                    }
                    selectedMap
                }
            })
        PosFeedJob.update(true, replay, PosFeed.Status(PosFeed.State.CONNECTING), "", false)
        NoticeRecovery.reconcile(this)
        wake = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "fit3:pos-feed").apply { acquire(12 * 60 * 60 * 1000L) }
        if (!replay) startLocation(latest)
        val app = applicationContext
        Thread({
            try { feed.supervise { body -> BandLink.use(app, LINK_TIMEOUT_MS, LOCK_WAIT_MS, who = WHO, drains = true, cancelled = { PosFeedJob.cancel }) { body(it) } } }
            catch (e: Exception) { PosFeedJob.update(true, status = feed.lastStatus.copy(state = PosFeed.State.STOPPED, error = "${e.javaClass.simpleName}: ${e.message}")) }
            finally { NoticeRecovery.stopGps(app, cancel = false); GpsRequest.ackStop(app); stopLocation(); wake?.let { if (it.isHeld) it.release() }; stopSelf() }
        }, "pos-feed").start()
        return START_NOT_STICKY
    }

    private fun startLocation(into: LatestFix) {
        val lm = getSystemService(LocationManager::class.java); locations = lm
        selection = LocationSelection()
        fun updateNotice() {
            val notice = when {
                !hasLocationPermission(this) -> getString(R.string.pos_feed_allow_location)
                locationProviders().none { runCatching { lm.isProviderEnabled(it) }.getOrDefault(false) } -> getString(R.string.pos_feed_gps_off)
                else -> ""
            }
            PosFeedJob.update(PosFeedJob.running, notice = notice)
        }
        GpsDiagnostics.providersChosen(locationProviders(), runCatching { lm.allProviders }.getOrDefault(emptyList()))
        val f = LocationFeeder(PlatformLocationSource(lm, ::locationProviders, ::updateNotice), selection, { SystemClock.elapsedRealtime() }) { fix, at ->
            into.offer(fix); LastFix.set(fix, at)
        }
        feeder = f
        f.start()
        updateNotice()
        main.postDelayed(tick, TICK_MS)
    }

    private fun locationProviders(): List<String> {
        val all = runCatching { locations?.allProviders.orEmpty() }.getOrDefault(emptyList())
        val fine = checkSelfPermission(android.Manifest.permission.ACCESS_FINE_LOCATION) == android.content.pm.PackageManager.PERMISSION_GRANTED
        return GpsDiagnostics.chooseProviders(android.os.Build.VERSION.SDK_INT, all, fine)
    }

    /** Called from the feed thread about once a second: what the band is told while it waits (see [GpsStatus.evaluate]). */
    private fun gpsCheck(hasFix: Boolean, elapsedMs: Long): Pair<GpsStatus.State, GpsStatus.Reason> {
        val lm = locations
        val permission = hasLocationPermission(this)
        val providers = locationProviders()
        val enabled = providers.any { runCatching { lm?.isProviderEnabled(it) == true }.getOrDefault(false) }
        // Whether a usable fix was accepted, not whether one reached the band: with no active band map nothing is written, yet location works.
        val state = GpsStatus.evaluate(permission, providers.isNotEmpty(), enabled, selection.hasUsableFix(SystemClock.elapsedRealtime()), elapsedMs,
            otherPermissionsMissing = AppPermissions.blockedOtherThanLocation(this))
        val notice = if (state.first != GpsStatus.State.UNAVAILABLE) "" else when (state.second) {
            GpsStatus.Reason.PERMISSION -> getString(R.string.pos_feed_allow_location)
            GpsStatus.Reason.LOCATION_OFF -> getString(R.string.pos_feed_gps_off)
            GpsStatus.Reason.PROVIDER -> getString(R.string.pos_feed_no_provider)
            GpsStatus.Reason.PERMISSIONS -> getString(R.string.pos_feed_more_permissions)
            GpsStatus.Reason.TIMEOUT -> getString(R.string.pos_feed_fix_timeout)
            else -> ""
        }
        if (PosFeedJob.notice != notice) PosFeedJob.update(PosFeedJob.running, notice = notice)
        // Checked every second, also while the notice text stays the same (the next missing permission after one is granted);
        // REPEAT prompts once per missing permission until it is granted, never on every check.
        if (state.second == GpsStatus.Reason.PERMISSION) PermissionPrompt.ask(this, AppPermissions.Need.LOCATION, R.string.gps_need_location, PermissionPrompt.Source.REPEAT)
        if (state.second == GpsStatus.Reason.PERMISSIONS) AppPermissions.missing(this).firstOrNull { it.blocking && it != AppPermissions.Need.LOCATION }
            ?.let { PermissionPrompt.ask(this, it, R.string.gps_need_permissions, PermissionPrompt.Source.REPEAT) }
        return state
    }

    /** Cancels every pending location request (updates and the one-shot); idempotent, never blocks. */
    private fun stopLocation() { main.removeCallbacks(tick); feeder?.stop(); feeder = null }

    private fun foreground(replay: Boolean) {
        val n = GpsServiceNotice.build(this)
        if (android.os.Build.VERSION.SDK_INT >= 29) {
            var type = ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
            if (!replay) type = type or ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION
            startForeground(GpsServiceNotice.ID, n, type)
        } else startForeground(GpsServiceNotice.ID, n)
    }

    override fun onDestroy() { main.removeCallbacks(forceStop); NoticeRecovery.stopGps(this, cancel = true); stopLocation(); wake?.let { if (it.isHeld) it.release() }; super.onDestroy() }
}

/**
 * The platform [LocationManager] as a [LocationSource] (fused, network, GPS; no Play Services). Network and fused ask every 2 s, GPS every 1 s
 * (the feed writes at most once a second). [GpsDiagnostics.chooseProviders] picks them: the platform fused provider on Android 12+, network on older phones. Providers register independently: an unavailable or disallowed one must not block the others.
 * The one-shot coarse request ([LocationManager.getCurrentLocation], API 30+) uses a [android.os.CancellationSignal] that the handle cancels.
 */
private class PlatformLocationSource(private val lm: LocationManager, private val providers: () -> List<String>, private val providerChanged: () -> Unit) : LocationSource {
    private fun sample(loc: Location, provider: String = loc.provider ?: "?"): LocationSample {
        GpsDiagnostics.sample(provider)
        val acc = if (loc.hasAccuracy()) loc.accuracy.toDouble() else NO_ACCURACY_M
        return LocationSample(Fix(loc.latitude, loc.longitude, acc), loc.elapsedRealtimeNanos / 1_000_000)
    }

    override fun lastKnown(): List<LocationSample> = providers().mapNotNull { p ->
        runCatching { if (lm.isProviderEnabled(p)) lm.getLastKnownLocation(p)?.let { sample(it, p) } else null }.getOrNull()
    }

    override fun updates(onSample: (LocationSample) -> Unit): AutoCloseable {
        val l = object : LocationListener {
            override fun onLocationChanged(loc: Location) { onSample(sample(loc, loc.provider ?: "?")) }
            override fun onProviderEnabled(provider: String) { providerChanged() }
            override fun onProviderDisabled(provider: String) { providerChanged() }
            @Deprecated("API < 29") override fun onStatusChanged(provider: String?, status: Int, extras: Bundle?) {}
        }
        for (p in providers()) {
            val interval = if (p == LocationManager.GPS_PROVIDER) 1000L else 2000L
            runCatching { lm.requestLocationUpdates(p, interval, 0f, l, Looper.getMainLooper()) }
                .onSuccess { GpsDiagnostics.requested(p, null) }
                .onFailure { GpsDiagnostics.requested(p, it.javaClass.simpleName); android.util.Log.w("PosFeedService", "Location provider $p: ${it.javaClass.simpleName}") }
        }
        return AutoCloseable { runCatching { lm.removeUpdates(l) } }
    }

    override fun quickCoarse(onSample: (LocationSample) -> Unit): AutoCloseable {
        if (android.os.Build.VERSION.SDK_INT < 30) return AutoCloseable {}
        val signal = android.os.CancellationSignal()
        for (p in providers().filter { it != LocationManager.GPS_PROVIDER }) {
            runCatching { lm.getCurrentLocation(p, signal, java.util.concurrent.Executor { it.run() }) { loc -> if (loc != null) onSample(sample(loc, p)) } }
        }
        return AutoCloseable { runCatching { signal.cancel() } }
    }

    private companion object { const val NO_ACCURACY_M = 2000.0 }
}
