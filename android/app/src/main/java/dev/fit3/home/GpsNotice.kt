package dev.fit3.home

import android.app.*
import android.content.*

/**
 * The "GPS transmitting" notification: posted while the live position feed runs, cancelled when it stops. It is what the
 * band's watch-face pin patch looks for (package [Notifications]'s, and a title or text starting with [PREFIX]), and it
 * has its own channel and id so the band keeps it apart from the generic controls notice ([Notifications.CHANNEL], id 1).
 *
 * - The title identifies the status-file reply protocol, and it has the same RemoteInput reply as the
 *   controls notice: the band's apps answer the newest notice of this package, which may be this one while the feed runs.
 * - It is a normal notification, separate from [GpsServiceNotice], and carries a Stop action next to the reply input.
 * - Normal importance, alert once. Posted once per feed and never updated in place.
 * - Dismissing it (on the band the phone cancels it too) reposts it while the feed still runs, at most
 *   [Notifications.RESTORE_LIMIT] times per [Notifications.RESTORE_WINDOW_MS], with a delayed retry after the limit.
 */
object GpsNotice {
    // A new channel is required: Android preserves the old channel's LOW importance on upgrades.
    const val CHANNEL = "fit3-gps-v2"
    const val ID = 22
    const val PREFIX = "GPS "
    const val TITLE = "GPS transmitting"
    const val TEXT = ""
    private const val PREFS = "band"
    private const val RESTORES = "gps_restores"

    /** What the band-side matcher requires (pure, unit-tested). */
    fun matches(title: String, text: String) = title.startsWith(PREFIX) || text.startsWith(PREFIX)

    fun show(context: Context) = context.getSystemService(NotificationManager::class.java).notify(ID, build(context))

    /** Normal band-facing notice: never pass this notification/id to startForeground. */
    fun build(context: Context): Notification {
        val manager = context.getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel(CHANNEL, TITLE, NotificationManager.IMPORTANCE_DEFAULT))
        val stopIntent = PendingIntent.getService(context, 6, Intent(context, PosFeedService::class.java).setAction(PosFeedService.ACTION_STOP), PendingIntent.FLAG_IMMUTABLE)
        val stop = Notification.Action.Builder(null, context.getString(R.string.pos_feed_stop), stopIntent).build()
        val reply = PendingIntent.getBroadcast(context, 4, Intent(context, ReplyReceiver::class.java), PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE)
        val dismissed = PendingIntent.getBroadcast(context, 5, Intent(context, GpsDismissReceiver::class.java), PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)
        val input = RemoteInput.Builder(Notifications.REPLY).setLabel("Command").setAllowFreeFormInput(false).build()
        val action = Notification.Action.Builder(android.R.drawable.ic_menu_send, "", reply).addRemoteInput(input).setSemanticAction(Notification.Action.SEMANTIC_ACTION_REPLY).build()
        val style = Notification.MessagingStyle(TITLE).addMessage(Notification.MessagingStyle.Message(TEXT, System.currentTimeMillis(), android.app.Person.Builder().setName(TITLE).setIcon(NoticeIcons.contact(context)).build()))
        return Notification.Builder(context, CHANNEL).setSmallIcon(R.drawable.ic_notification_band).setLargeIcon(NoticeIcons.contact(context)).setContentTitle(TITLE).setStyle(style)
            .addAction(action).addAction(stop).setOnlyAlertOnce(true).setDeleteIntent(dismissed).build()
    }

    /** An app cancel sends no delete intent, so this never triggers a repost. */
    fun cancel(context: Context) = context.getSystemService(NotificationManager::class.java).cancel(ID)

    @Synchronized fun claimRestore(context: Context, now: Long): Boolean {
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val history = prefs.getString(RESTORES, "")!!.split(',').mapNotNull { it.toLongOrNull() }
        val (ok, kept) = Notifications.allowRestore(history, now)
        prefs.edit().putString(RESTORES, kept.joinToString(",")).commit()
        return ok
    }
}

/** Android's required service notice. Kept local to the phone, with no GPS-pin prefix or reply action. */
object GpsServiceNotice {
    const val CHANNEL = "fit3-location-service"
    const val ID = 23
    const val TITLE = "Fit 3 location service"

    fun build(context: Context): Notification {
        context.getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel(CHANNEL, "Location service", NotificationManager.IMPORTANCE_LOW))
        val pending = PendingIntent.getService(context, 6, Intent(context, PosFeedService::class.java).setAction(PosFeedService.ACTION_STOP), PendingIntent.FLAG_IMMUTABLE)
        val stop = Notification.Action.Builder(null, context.getString(R.string.pos_feed_stop), pending).build()
        return Notification.Builder(context, CHANNEL).setSmallIcon(R.drawable.ic_notification_band)
            .setContentTitle(TITLE).setLocalOnly(true).setOngoing(true).setOnlyAlertOnce(true).addAction(stop).build()
    }
}

/** Reposts the GPS notification after a dismissal, but only while the position feed is running. */
class GpsDismissReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        NoticeRecovery.reconcile(context)
    }
}
