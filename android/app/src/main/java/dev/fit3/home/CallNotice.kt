package dev.fit3.home

import android.Manifest
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build

/**
 * The test switch beside [CallNameLink]: an ordinary notification of our own with the caller's name, for Galaxy Wearable to forward.
 * Off by default. The name is only held in memory and in the posted notification: never logged or written to storage.
 */
object CallNotice {
    private const val CHANNEL = "fit3-wa-call"
    /** Not used by any other notice of the app. */
    const val ID = 60
    /** The notice goes away by itself if the call notification's removal is never seen. */
    private const val TIMEOUT_MS = 60_000L
    private const val PREFS = "band"
    private const val ENABLED = "wa_call_test_notice"
    private val state = CallNoticeState()

    fun enabled(context: Context) = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(ENABLED, false)

    @Synchronized fun setEnabled(context: Context, on: Boolean) {
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(ENABLED, on).apply()
        if (!on) apply(context, state.reset())
    }

    /** A notification of WhatsApp or the phone app was posted or updated; [call] is null when it is not an incoming call. */
    @Synchronized fun onSource(context: Context, key: String, call: WhatsAppCallSelection.Input?) {
        if (!enabled(context)) return
        apply(context, if (call == null) state.ended(key) else state.incoming(key, WhatsAppCallSelection.callerName(call)))
    }

    @Synchronized fun onRemoved(context: Context, key: String) = apply(context, state.ended(key))
    @Synchronized fun onDisconnected(context: Context) = apply(context, state.reset())
    @Synchronized fun onConnected(activeKeys: Set<String>) = state.retain(activeKeys)
    @Synchronized fun onDismissed() = state.dismissed()

    /** Notifications are optional here: a missing permission or a system refusal is silently ignored. */
    private fun apply(context: Context, action: CallNoticeState.Action) {
        if (action == CallNoticeState.Action.None) return
        runCatching {
            val manager = context.getSystemService(NotificationManager::class.java)
            if (action !is CallNoticeState.Action.Post) { manager.cancel(ID); return }
            if (Build.VERSION.SDK_INT >= 33 && context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) return
            // Silent on the phone: it is already ringing.
            manager.createNotificationChannel(NotificationChannel(CHANNEL, context.getString(R.string.wa_call_channel), NotificationManager.IMPORTANCE_DEFAULT)
                .apply { setSound(null, null); enableVibration(false) })
            val dismissed = PendingIntent.getBroadcast(context, ID, Intent(context, CallDismissReceiver::class.java), PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)
            manager.notify(ID, Notification.Builder(context, CHANNEL)
                .setSmallIcon(R.drawable.ic_notification_band)
                .setContentTitle(action.name)
                .setContentText(context.getString(R.string.wa_call_text))
                .setCategory(Notification.CATEGORY_MESSAGE)
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setOnlyAlertOnce(true)
                .setTimeoutAfter(TIMEOUT_MS)
                .setDeleteIntent(dismissed)
                .build())
        }
    }
}

class CallDismissReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) = CallNotice.onDismissed()
}
