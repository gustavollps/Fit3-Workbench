package dev.fit3.home

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import dev.fit3.home.AppPermissions.Need

/**
 * A feature (a band request, a running feed, an in-app button) found a permission missing: post a notification for it and, while the app is on
 * screen, open the Settings > Permissions pop-up with that button blinking ([PermissionsDialog]). Tapping the notification opens the same pop-up.
 *
 * No repeats: [Source.REPEAT] callers (a loop that checks every second, such as the GPS feed) prompt once per need until it is granted; a
 * [Source.REQUEST] (one band or user request) prompts again only after [REQUEST_GAP_MS], which folds duplicate deliveries. The notification keeps
 * one id per need and alerts only once; an open pop-up is refreshed, never stacked.
 * [Need.NOTIFICATIONS] has no notification (it would be hidden): only the pop-up.
 */
object PermissionPrompt {
    enum class Source { REQUEST, REPEAT }
    const val EXTRA_NEED = "permission_need"
    private const val CHANNEL = "fit3-permissions"
    private const val ID_BASE = 40
    const val REQUEST_GAP_MS = 5_000L

    /** Set by the resumed activity: opens the pop-up for a need. Called on the main thread. */
    @Volatile var foreground: ((Need) -> Unit)? = null
    private val asked = HashMap<Need, Long>()
    private val main by lazy { Handler(Looper.getMainLooper()) }

    /** Pure: whether a new prompt for a need is due, given when it was last prompted (null = never, or granted since). */
    fun due(source: Source, nowMs: Long, lastMs: Long?): Boolean = lastMs == null || (source == Source.REQUEST && nowMs - lastMs >= REQUEST_GAP_MS)

    fun ask(context: Context, need: Need, text: Int, source: Source = Source.REQUEST) {
        val app = context.applicationContext
        val missing = AppPermissions.missing(app)
        val now = SystemClock.elapsedRealtime()
        synchronized(asked) {
            asked.keys.retainAll(missing.toSet())
            if (need !in missing || !due(source, now, asked[need])) return
            // Counted only when it reaches the user: notifications off and the app closed show nothing, so a later check may still prompt.
            val posted = need != Need.NOTIFICATIONS && runCatching { post(app, need, text) }.getOrDefault(false)
            val onScreen = foreground != null
            if (!posted && !onScreen) return
            asked[need] = now
        }
        main.post { foreground?.invoke(need) }
    }

    /** Removes the notifications of needs that are granted now (called whenever the app re-checks permissions). */
    fun clearGranted(context: Context, missing: List<Need>) {
        val manager = context.getSystemService(NotificationManager::class.java)
        synchronized(asked) { asked.keys.retainAll(missing.toSet()) }
        for (n in Need.values()) if (n !in missing) manager.cancel(ID_BASE + n.ordinal)
    }

    fun tapIntent(context: Context, need: Need): PendingIntent {
        val intent = Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP).putExtra(EXTRA_NEED, need.name)
        return PendingIntent.getActivity(context, ID_BASE + need.ordinal, intent, PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)
    }

    private fun post(context: Context, need: Need, text: Int): Boolean {
        val manager = context.getSystemService(NotificationManager::class.java)
        if (!manager.areNotificationsEnabled()) return false
        manager.createNotificationChannel(NotificationChannel(CHANNEL, context.getString(R.string.perm_channel), NotificationManager.IMPORTANCE_DEFAULT))
        manager.notify(ID_BASE + need.ordinal, Notification.Builder(context, CHANNEL).setSmallIcon(R.drawable.ic_notification_band)
            .setContentTitle(context.getString(PermissionsDialog.titleOf(need))).setContentText(context.getString(text))
            .setStyle(Notification.BigTextStyle().bigText(context.getString(text)))
            .setContentIntent(tapIntent(context, need)).setAutoCancel(true).setOnlyAlertOnce(true).build())
        return true
    }
}
