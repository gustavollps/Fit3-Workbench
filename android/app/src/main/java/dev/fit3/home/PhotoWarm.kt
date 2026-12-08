package dev.fit3.home

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.IBinder
import android.os.SystemClock

/**
 * A warm band session for the Photo app (docs/photo-app.md "Warm link"). A cold RFCOMM connect costs seconds (3.1 s measured, docs/todo-sync.md),
 * so while the Photo app is open on the band the companion keeps one session connected: the band replies "PHOTO OPEN" when it opens and every
 * minute after, "PHOTO CLOSE" when it closes. [PhotoRequests] then writes the picture through that session ([BandLink.use] with viaHolder) instead of connecting.
 * The session drains queued short jobs, yields to any caller that needs its own session (reconnecting afterwards while the app is still open),
 * and ends when the band stops sending beats (it was closed abnormally or went out of range), on a failure, or on "PHOTO CLOSE".
 * A cheap read of the photo status file every [PING_MS] keeps the idle socket exercised and notices a dead link.
 */
object PhotoWarm {
    const val WHO = "Photo warm link"
    /** Beats are sent every minute ([PF_BEAT_MS] in watch/photofile.h); two and a half missed ones mean the app is gone. */
    const val BEAT_GRACE_MS = 150_000L
    const val PING_MS = 20_000L
    private const val SESSION_MS = 60 * 60_000L
    /** No band traffic or loop pass for this long closes the socket: a read that blocks on a silent band must not hold the link for [SESSION_MS]. The loop passes every 40 ms and a picture write reports progress, so only a stall trips it. */
    const val STALL_MS = 60_000L
    private const val LOG = "PhotoWarm"
    @Volatile private var beatAt = 0L
    @Volatile var wanted = false; private set
    @Volatile private var running = false

    /** Pure: the warm link is still wanted while the band's last beat is recent. */
    fun fresh(nowMs: Long, beatMs: Long) = nowMs - beatMs < BEAT_GRACE_MS

    fun open(context: Context) {
        beatAt = SystemClock.elapsedRealtime(); wanted = true
        if (running) return
        try { context.startForegroundService(Intent(context, PhotoWarmService::class.java)) }
        catch (e: Exception) { wanted = false; android.util.Log.w(LOG, "not started: ${e.message}") }   // a refused start only costs the warm start: requests connect on their own
    }
    internal fun stop() { wanted = false }
    fun close(context: Context) {
        stop()
        BandLink.abort(WHO)                                     // closes a socket the holder thread is blocked on; false when it holds nothing
        context.stopService(Intent(context, PhotoWarmService::class.java))
    }

    /** The holder: runs on the service's thread until the app closes, the beats stop or the link fails. Returns when it ends. */
    internal fun hold(context: Context) {
        running = true
        try {
            while (wanted && fresh(SystemClock.elapsedRealtime(), beatAt)) {
                try {
                    BandLink.use(context, SESSION_MS, 5_000, who = WHO, drains = true, idleMs = STALL_MS, cancelled = { !wanted }) { f ->
                        var next = SystemClock.elapsedRealtime() + PING_MS
                        while (wanted && fresh(SystemClock.elapsedRealtime(), beatAt)) {
                            BandLink.activity(); BandLink.drainPending(f)
                            if (SystemClock.elapsedRealtime() >= next) { f.read(PhotoFrame.STATUS_PATH, 64); next = SystemClock.elapsedRealtime() + PING_MS }
                            Thread.sleep(40)
                        }
                    }
                } catch (_: LinkGate.Yield) {                       // another operation needs its own session: reconnect after it
                    Thread.sleep(300)
                } catch (e: LinkException) {
                    if (e.kind != SyncError.BAND_BUSY) { android.util.Log.w(LOG, "ended: ${e.message}"); break }
                    Thread.sleep(500)                               // a longer operation still holds the link
                } catch (e: Exception) { android.util.Log.w(LOG, "ended: ${e.message}"); break }
            }
        } finally { running = false; wanted = false }
    }
}

/** Foreground service (connectedDevice) that keeps the process alive while [PhotoWarm] holds the session. Local-only low-priority notice. */
class PhotoWarmService : Service() {
    private var worker: Thread? = null
    override fun onBind(intent: Intent?): IBinder? = null
    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val manager = getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel("fit3-photo-link", "Photo link", NotificationManager.IMPORTANCE_LOW))
        val notice = Notification.Builder(this, "fit3-photo-link").setSmallIcon(R.drawable.ic_notification_band).setContentTitle("Fit 3 photo link").setLocalOnly(true).setOngoing(true).build()
        startForeground(24, notice, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        if (worker?.isAlive != true) worker = Thread({ PhotoWarm.hold(applicationContext); stopSelf() }, "photo-warm").apply { isDaemon = true; start() }
        return START_NOT_STICKY
    }
    override fun onDestroy() { PhotoWarm.stop(); BandLink.abort(PhotoWarm.WHO); super.onDestroy() }
}
