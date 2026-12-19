package dev.fit3.home

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import dev.fit3.home.map.GpsStatus

/**
 * The band's Map app replies "GPS ON" to the companion notification to start the live position feed (docs/map-app.md).
 * The reply arrives in [ReplyReceiver] in the background.
 *
 * UNVERIFIED: whether a notification-reply PendingIntent exempts the app from Android 12+'s ban on starting a foreground service from the
 * background. If the start is refused, a "Tap to start GPS" notification opens the app, which starts the feed from the foreground.
 * Not tested on a device.
 */
object GpsRequest {
    private const val CHANNEL = "fit3-gps-request"
    private const val NOTIFICATION = 21
    const val EXTRA_START = "start_gps"

    enum class Action { IGNORE, NEED_ROUTE, NEED_LOCATION, NEED_PERMISSIONS, START }

    // An OFF reply may arrive after startForegroundService returns but before its
    // onStartCommand. Remember that cancellation until the service consumes it.
    private var pendingBandStart = false
    private var cancelledBandStart = false
    @Synchronized internal fun queueBandStart() { pendingBandStart = true; cancelledBandStart = false }
    @Synchronized internal fun cancelBandStart() { if (pendingBandStart) cancelledBandStart = true }
    @Synchronized internal fun consumeBandStart(): Boolean {
        val cancelled = pendingBandStart && cancelledBandStart
        pendingBandStart = false; cancelledBandStart = false
        return cancelled
    }

    /** Pure decision, in this order: a feed already running is left alone; a route is needed; then the location permission, then the other blocking ones ([AppPermissions]). */
    fun decide(running: Boolean, hasRoute: Boolean, hasLocation: Boolean, hasOtherPermissions: Boolean = true): Action = when {
        running -> Action.IGNORE
        !hasRoute -> Action.NEED_ROUTE
        !hasLocation -> Action.NEED_LOCATION
        !hasOtherPermissions -> Action.NEED_PERMISSIONS
        else -> Action.START
    }

    fun handle(context: Context) {
        val hasLocation = hasLocationPermission(context)
        // The actual map is read on the band connection, so an area map needs no route.
        val action = decide(PosFeedJob.running, true, hasLocation, !AppPermissions.blockedOtherThanLocation(context))
        when (action) {
            Action.IGNORE -> {}
            Action.NEED_ROUTE -> { post(context, R.string.gps_need_route, openApp(context, start = false)); tellBand(context, GpsStatus.Reason.NO_ROUTE) }
            // Notification plus, with the app on screen, the Settings pop-up with that permission's button blinking (PermissionPrompt).
            Action.NEED_LOCATION -> { cancel(context); PermissionPrompt.ask(context, AppPermissions.Need.LOCATION, R.string.gps_need_location); tellBand(context, GpsStatus.Reason.PERMISSION) }
            Action.NEED_PERMISSIONS -> {
                cancel(context)
                val need = AppPermissions.missing(context).firstOrNull { it.blocking && it != AppPermissions.Need.LOCATION } ?: AppPermissions.Need.BACKGROUND
                PermissionPrompt.ask(context, need, R.string.gps_need_permissions); tellBand(context, GpsStatus.Reason.PERMISSIONS)
            }
            Action.START -> try {
                queueBandStart()
                PosFeedService.start(context, false, bandRequest = true)
                cancel(context)
            } catch (e: Exception) {   // ForegroundServiceStartNotAllowedException (Android 12+) is an IllegalStateException
                consumeBandStart()
                post(context, R.string.gps_tap_to_start, openApp(context, start = true))
                tellBand(context, GpsStatus.Reason.START_REQUIRED)
            }
        }
    }

    fun stop(context: Context) {
        cancel(context)
        cancelBandStart()
        if (PosFeedJob.running) { stopAck = true; runCatching { PosFeedJob.requestStop(context) } }
        else tellBand(context, GpsStatus.State.STOPPED, GpsStatus.Reason.NONE)   // nothing was running: the band still gets its answer
    }

    // The band waits for a STOPPED record after "GPS OFF"; the feed's thread sends it once the position session is closed (PosFeedService).
    @Volatile private var stopAck = false
    fun ackStop(context: Context) { if (stopAck) { stopAck = false; tellBand(context, GpsStatus.State.STOPPED, GpsStatus.Reason.NONE) } }

    private val writer = java.util.concurrent.Executors.newSingleThreadExecutor { r -> Thread(r, "gps-status").apply { isDaemon = true } }

    /** No feed will run, so nothing else would tell the band: one short band session writes "GPS unavailable" (best effort; the band's own wait then shows "No reply"). */
    private fun tellBand(context: Context, reason: GpsStatus.Reason) = tellBand(context, GpsStatus.State.UNAVAILABLE, reason)
    private fun tellBand(context: Context, state: GpsStatus.State, reason: GpsStatus.Reason) {
        val app = context.applicationContext
        runCatching { writer.execute {
            runCatching { BandLink.use(app, timeoutMs = 20_000, lockWaitMs = 3_000, who = "GPS status", viaHolder = true, key = GpsStatus.PATH) {
                it.write(GpsStatus.PATH, GpsStatus(GpsStatus.nextSequence(), state, reason).encode()) } }
                .onFailure { android.util.Log.w("GpsRequest", "status not delivered: ${it.message}") }
        } }
    }

    private fun openApp(context: Context, start: Boolean): PendingIntent {
        val intent = Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP)
            .putExtra("tab", "map").putExtra(EXTRA_START, start)
        return PendingIntent.getActivity(context, if (start) 21 else 20, intent, PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)
    }

    private fun cancel(context: Context) = context.getSystemService(NotificationManager::class.java).cancel(NOTIFICATION)

    private fun post(context: Context, text: Int, tap: PendingIntent) {
        val manager = context.getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel(CHANNEL, context.getString(R.string.gps_channel), NotificationManager.IMPORTANCE_DEFAULT))
        manager.notify(NOTIFICATION, Notification.Builder(context, CHANNEL).setSmallIcon(R.drawable.ic_notification_band)
            .setContentTitle(context.getString(R.string.app_name)).setContentText(context.getString(text)).setContentIntent(tap).setAutoCancel(true).build())
    }
}
