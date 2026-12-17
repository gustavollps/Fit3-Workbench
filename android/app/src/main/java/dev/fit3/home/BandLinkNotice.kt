package dev.fit3.home

import android.Manifest
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build

/** Phone-only progress for the current link holder, independent of an Activity's lifecycle. */
object BandLinkNotice {
    private const val CHANNEL = "fit3-band-progress"
    private const val ID = 27
    private var initialized = false

    @Synchronized fun ensure(context: Context) {
        if (initialized) return
        val app = context.applicationContext
        BandLink.listeners.add { update(app) }
        BandPrepare.listeners.add { update(app) }
        initialized = true
        update(app)
    }

    @Synchronized private fun update(context: Context) {
        // Notifications are optional: they must never interrupt a band operation.
        runCatching {
            val manager = context.getSystemService(NotificationManager::class.java)
            val holder = BandLink.holder
            val steady = BandPrepare.shownFor(holder)
            if (holder == null && steady == null) {
                manager.cancel(ID)
                return
            }
            if (Build.VERSION.SDK_INT >= 33 && context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) return
            manager.createNotificationChannel(NotificationChannel(CHANNEL, "Band operation progress", NotificationManager.IMPORTANCE_LOW))
            val intent = PendingIntent.getActivity(context, 0, Intent(context, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
            val percent = if (steady != null) null else holder?.progress
            val text = steady ?: (holder!!.label + (percent?.let { " · $it%" } ?: ""))
            val notification = Notification.Builder(context, CHANNEL)
                .setSmallIcon(R.drawable.ic_notification_band)
                .setContentTitle("Band link in use")
                .setContentText(text)
                .setContentIntent(intent)
                .setLocalOnly(true)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setProgress(100, percent ?: 0, percent == null)
                .build()
            manager.notify(ID, notification)
        }
    }
}
