package dev.fit3.home

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.RemoteInput
import android.content.Context
import android.content.Intent
import android.os.SystemClock
import android.util.Log
import java.text.DateFormat
import java.util.Date
import java.util.UUID

/** An opt-in, non-actuating notification experiment. No backend or scene calls. */
object BandProof {
    const val ACTION = "dev.fit3.home.SAFE_BAND_PING"
    private const val INPUT = "safe_ping"
    private const val CHANNEL = "fit3-safe-ping"
    private const val NOTIFICATION = 2
    private const val TAG = "Fit3BandProof"

    fun post(context: Context) {
        val manager = context.getSystemService(NotificationManager::class.java)
        check(manager.areNotificationsEnabled()) { "Allow app notifications before posting the safe PING test" }
        val nonce = UUID.randomUUID().toString()
        check(context.getSharedPreferences("band-proof", Context.MODE_PRIVATE).edit()
            .putString("active_nonce", nonce)
            .putLong("posted_elapsed", SystemClock.elapsedRealtime())
            .putLong("posted_at", System.currentTimeMillis()).commit()) { "Unable to save PING test session" }
        manager.createNotificationChannel(NotificationChannel(CHANNEL, "Safe band PING test", NotificationManager.IMPORTANCE_DEFAULT))
        val intent = Intent(context, ReplyReceiver::class.java).setAction(ACTION).putExtra("proof_nonce", nonce)
        val pending = PendingIntent.getBroadcast(context, NOTIFICATION, intent, PendingIntent.FLAG_CANCEL_CURRENT or PendingIntent.FLAG_MUTABLE)
        val input = RemoteInput.Builder(INPUT).setLabel("Safe test reply: PING")
            .setChoices(arrayOf("PING")).setAllowFreeFormInput(false).build()
        val action = Notification.Action.Builder(android.R.drawable.ic_menu_send, "Reply PING", pending).addRemoteInput(input).build()
        val style = Notification.MessagingStyle("Fit3 safe test").setConversationTitle("Safe PING test — no devices")
            .addMessage("On the Fit3, reply PING. This test never runs a scene or changes a device. Reply support on this band is still being checked.", System.currentTimeMillis(), "Fit3 safe test")
        manager.notify(NOTIFICATION, Notification.Builder(context, CHANNEL)
            .setSmallIcon(R.drawable.ic_notification_band)
            .setContentTitle("Fit3 safe PING test")
            .setStyle(style).addAction(action).setOnlyAlertOnce(true).setTimeoutAfter(600_000).build())
        Log.i(TAG, "Safe PING notification posted; no device action")
    }

    /** A local RemoteInput receipt cannot cryptographically establish watch origin. */
    fun receive(context: Context, intent: Intent) {
        if (intent.action != ACTION) return
        val prefs = context.getSharedPreferences("band-proof", Context.MODE_PRIVATE)
        val active = prefs.getString("active_nonce", null) ?: return
        if (intent.getStringExtra("proof_nonce") != active) return
        val age = SystemClock.elapsedRealtime() - prefs.getLong("posted_elapsed", -1)
        if (age !in 0..600_000) return
        val reply = RemoteInput.getResultsFromIntent(intent)?.getCharSequence(INPUT)?.toString()
        if (reply != "PING") return
        val count = prefs.getLong("receipt_count", 0) + 1
        val saved = prefs.edit().putLong("receipt_count", count)
            .putLong("last_received_at", System.currentTimeMillis())
            .putString("last_received_nonce", active).commit()
        if (saved) Log.i(TAG, "PING RemoteInput receipt saved; origin unverified; no device action; count=$count")
        else Log.w(TAG, "PING RemoteInput received but durable receipt save failed; no device action")
    }

    fun status(context: Context): String {
        val prefs = context.getSharedPreferences("band-proof", Context.MODE_PRIVATE)
        val stamp = prefs.getLong("last_received_at", 0)
        val active = prefs.getString("active_nonce", null)
        val current = active != null && active == prefs.getString("last_received_nonce", null)
        val last = if (stamp > 0) DateFormat.getDateTimeInstance().format(Date(stamp)) else "none"
        val age = SystemClock.elapsedRealtime() - prefs.getLong("posted_elapsed", -1)
        val state = if (active == null) "Not posted" else if (current) "PING received for current test"
            else if (age !in 0..600_000) "Expired: post a new PING test"
            else "Waiting for PING (test expires after 10 minutes)"
        return "Safe band test: $state. Saved RemoteInput receipts: ${prefs.getLong("receipt_count", 0)}; last: $last. Origin unverified: a phone reply also produces a receipt. No devices are operated."
    }
}
