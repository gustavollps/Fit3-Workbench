package dev.fit3.home

import android.Manifest
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.os.Handler
import android.os.IBinder
import android.os.Looper

/** Reconnect delays for [BleListenService]: 2 s, 5 s, 15 s, then every 30 s. [attempt] counts failures since the last good connect, from 0. */
object BleListenBackoff {
    fun delayMs(attempt: Int): Long = when {
        attempt <= 0 -> 2_000L
        attempt == 1 -> 5_000L
        attempt == 2 -> 15_000L
        else -> 30_000L
    }
}

/**
 * Fast Home controls over BLE (docs/ble-reserved-seq-probe.md). Foreground service (connectedDevice) that owns [BleListenProbe]:
 * reconnects with [BleListenBackoff] when the GATT drops, immediately on the band's ACL_CONNECTED and on Bluetooth turning on,
 * restarts after process death (START_STICKY), holds no wake lock, writes no file. Runs only while the setting
 * ([enabled]) is on. The notification is refreshed only when its state changes ("Ready" / "Band link down").
 */
class BleListenService : Service() {
    companion object {
        const val ACTION_START = "dev.fit3.home.action.BLE_LISTEN_START"
        const val ACTION_STOP = "dev.fit3.home.action.BLE_LISTEN_STOP"
        private const val WATCHDOG_MS = 5 * 60_000L
        private const val KEY_NO_FG = "ble_no_foreground"
        @Volatile private var instance: BleListenService? = null

        /** "Samsung mode" (the default): no foreground service and no notification. Like Samsung's Accessory service the link is held by an autoConnect GATT,
         *  and an allow-while-idle alarm ([BleWatchdogReceiver]) revives the process. Whether Android keeps it alive is what the test measures. */
        fun noForeground(ctx: Context) = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_NO_FG, true)
        fun setNoForeground(ctx: Context, on: Boolean) {
            ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY_NO_FG, on).commit()
            stop(ctx)
            // onDestroy (which clears `active` and the watchdog) runs later on the main thread; starting before it would be a no-op.
            if (enabled(ctx)) android.os.Handler(android.os.Looper.getMainLooper()).postDelayed({ ensureRunning(ctx) }, 700)
        }
        private fun watchdogIntent(ctx: Context) = PendingIntent.getBroadcast(ctx, 8, Intent(ctx, BleWatchdogReceiver::class.java), PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        fun armWatchdog(ctx: Context) {
            runCatching { ctx.getSystemService(android.app.AlarmManager::class.java).setAndAllowWhileIdle(android.app.AlarmManager.ELAPSED_REALTIME_WAKEUP, android.os.SystemClock.elapsedRealtime() + WATCHDOG_MS, watchdogIntent(ctx)) }
        }
        fun cancelWatchdog(ctx: Context) { runCatching { ctx.getSystemService(android.app.AlarmManager::class.java).cancel(watchdogIntent(ctx)) } }
        /** Watchdog tick: start the service if it is not running, reconnect if its link is down; always re-arm. */
        fun watchdogTick(ctx: Context) {
            val svc = instance
            if (enabled(ctx) && permitted(ctx)) {
                if (svc == null) ensureRunning(ctx) else svc.kick()
                armWatchdog(ctx)
            }
        }
        private const val CHANNEL = "fit3-ble-commands"
        private const val ID = 31
        private const val TITLE = "Fit 3 commands"
        private const val PREFS = "band"
        private const val KEY_ENABLED = "ble_commands"

        /** "Fast commands over Bluetooth LE": default on. */
        fun enabled(ctx: Context) = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY_ENABLED, true)
        fun setEnabled(ctx: Context, on: Boolean) {
            ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY_ENABLED, on).commit()
            if (on) ensureRunning(ctx) else stop(ctx)
        }

        fun permitted(ctx: Context) = android.os.Build.VERSION.SDK_INT < 31 || ctx.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED

        /** Starts the service; false (never throws) when Android refuses, e.g. a foreground-service start from the background (Android 12+, stricter from 14). */
        fun start(ctx: Context): Boolean = try {
            val i = Intent(ctx.applicationContext, BleListenService::class.java).setAction(ACTION_START)
            if (noForeground(ctx)) ctx.applicationContext.startService(i) else ctx.applicationContext.startForegroundService(i); true
        } catch (e: Exception) { android.util.Log.w("BleListen", "Cannot start the service: ${e.javaClass.simpleName}"); false }

        fun stop(ctx: Context) { runCatching { ctx.applicationContext.stopService(Intent(ctx.applicationContext, BleListenService::class.java)) } }

        /** Starts the service when the setting is on, Bluetooth access is granted and it is not running. Returns whether it is now (being) running. */
        fun ensureRunning(ctx: Context): Boolean {
            if (!enabled(ctx) || !permitted(ctx)) return false
            if (active) return true
            return start(ctx)
        }

        @Volatile var active = false; private set
        /** True while the GATT link to the band is up (for the status card). */
        @Volatile var linked = false; private set
    }

    private val main = Handler(Looper.getMainLooper())
    private var attempt = 0
    private var alive = false
    /** True only after startForeground succeeded (Foreground service method); Samsung style never posts a notice. */
    private var foreground = false
    private val reconnect = Runnable {
        if (!alive) return@Runnable
        BleListenProbe.log("Reconnect attempt ${attempt}.")
        if (!BleListenProbe.connect(this)) scheduleReconnect()
    }
    private val radio = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            if (!alive || linked) return
            val now = when (intent.action) {
                BluetoothDevice.ACTION_ACL_CONNECTED -> {
                    val dev = if (android.os.Build.VERSION.SDK_INT >= 33) intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
                              else @Suppress("DEPRECATION") intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE)
                    dev != null && runCatching { BandProbe.bands(context).any { it.address == dev.address } }.getOrDefault(false)
                }
                BluetoothAdapter.ACTION_STATE_CHANGED -> intent.getIntExtra(BluetoothAdapter.EXTRA_STATE, -1) == BluetoothAdapter.STATE_ON
                else -> false
            }
            if (now) { BleListenProbe.log("Reconnecting now (${if (intent.action == BluetoothAdapter.ACTION_STATE_CHANGED) "Bluetooth on" else "band connected"})."); main.removeCallbacks(reconnect); main.post(reconnect) }
        }
    }
    private var radioRegistered = false
    override fun onBind(intent: Intent?): IBinder? = null

    fun kick() { main.post { if (alive && !linked) { BleListenProbe.log("Watchdog: link down, reconnecting."); main.removeCallbacks(reconnect); reconnect.run() } } }

    private fun scheduleReconnect() {
        if (!alive) return
        val d = BleListenBackoff.delayMs(attempt++)
        BleListenProbe.log("Reconnecting in ${d / 1000} s.")
        main.removeCallbacks(reconnect); main.postDelayed(reconnect, d)
    }

    private fun setLinked(up: Boolean) {
        if (linked == up) return
        linked = up
        if (alive && foreground) runCatching { getSystemService(NotificationManager::class.java).notify(ID, notification()) }   // only on a state change
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) { setEnabled(this, false); stopSelf(); return START_NOT_STICKY }
        if (!enabled(this) || !permitted(this)) { stopSelf(); return START_NOT_STICKY }
        if (noForeground(this)) {
            // Samsung style: no notice. Clear one left by the foreground method or by an older build that posted it on link changes.
            foreground = false
            runCatching { getSystemService(NotificationManager::class.java).cancel(ID) }
        } else try {
            val n = notification()
            if (android.os.Build.VERSION.SDK_INT >= 29) startForeground(ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE) else startForeground(ID, n)
            foreground = true
        } catch (e: Exception) { BleListenProbe.log("Cannot run in the foreground: ${e.javaClass.simpleName}"); stopSelf(); return START_NOT_STICKY }
        if (alive) return START_STICKY
        alive = true; active = true; attempt = 0; linked = false
        BleListenProbe.onConnected = { main.post { attempt = 0; setLinked(true) } }
        BleListenProbe.onDisconnected = { main.post { setLinked(false); scheduleReconnect() } }
        runCatching {
            registerReceiver(radio, IntentFilter().apply { addAction(BluetoothDevice.ACTION_ACL_CONNECTED); addAction(BluetoothAdapter.ACTION_STATE_CHANGED) })
            radioRegistered = true
        }
        instance = this; armWatchdog(this)
        // A null intent is a restart after process death: the log is empty then; just connect again.
        val fresh = intent != null
        if (!BleListenProbe.start(this, clear = fresh)) {
            if (fresh && BleListenProbe.text().contains("No bonded")) { stopSelf(); return START_NOT_STICKY }
            scheduleReconnect()
        }
        return START_STICKY
    }

    private fun notification(): Notification {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, "Fit 3 commands", NotificationManager.IMPORTANCE_MIN))
        val stopPi = PendingIntent.getService(this, 7, Intent(this, BleListenService::class.java).setAction(ACTION_STOP), PendingIntent.FLAG_IMMUTABLE)
        // Not setOngoing: on Android 14+ the user can swipe a foreground-service notification away (the service keeps running).
        // On Android 13 and older it cannot be dismissed whatever the flags.
        return Notification.Builder(this, CHANNEL).setSmallIcon(R.drawable.ic_notification_band)
            .setContentTitle(TITLE).setContentText(if (linked) "Ready" else "Band link down").setLocalOnly(true).setOnlyAlertOnce(true)
            .addAction(Notification.Action.Builder(null, "Stop", stopPi).build()).build()
    }

    override fun onDestroy() {
        alive = false; active = false; linked = false
        if (foreground) runCatching { getSystemService(NotificationManager::class.java).cancel(ID) }
        foreground = false
        main.removeCallbacksAndMessages(null)
        if (radioRegistered) runCatching { unregisterReceiver(radio) }
        radioRegistered = false
        cancelWatchdog(this); instance = null
        BleListenProbe.onConnected = null; BleListenProbe.onDisconnected = null
        BleListenProbe.stop()
        super.onDestroy()
    }
}
