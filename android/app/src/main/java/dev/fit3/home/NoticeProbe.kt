package dev.fit3.home

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.RemoteInput
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Probe for docs/band-data-paths.md section 10: how long does Wearable honour a notice's seq_id? A non-actuating PING notice that can be
 * posted, updated in place, reposted (new PendingIntent) and cancelled from adb (scripts/probe-notice), plus a log of every PING RemoteInput
 * that arrives, whatever state the notice is in. Runs nothing else; never touches a device or a scene.
 */
object NoticeProbe {
    const val CONTROL = "dev.fit3.home.action.NOTICE_PROBE"
    const val RECEIPT = "dev.fit3.home.action.NOTICE_PROBE_RECEIPT"
    private const val INPUT = "probe_ping"
    private const val ID = 3
    private const val KEEP = 60
    private fun prefs(c: Context) = c.getSharedPreferences("notice-probe", Context.MODE_PRIVATE)
    private fun now() = SimpleDateFormat("HH:mm:ss", Locale.US).format(Date())

    private fun build(c: Context, silent: Boolean, gen: Int, rev: Int, pending: PendingIntent): Notification {
        val manager = c.getSystemService(NotificationManager::class.java)
        val channel = if (silent) "fit3-probe-silent" else "fit3-probe"
        manager.createNotificationChannel(NotificationChannel(channel, if (silent) "Notice probe (silent)" else "Notice probe",
            if (silent) NotificationManager.IMPORTANCE_MIN else NotificationManager.IMPORTANCE_DEFAULT))
        val input = RemoteInput.Builder(INPUT).setLabel("Probe reply: PING").setChoices(arrayOf("PING")).setAllowFreeFormInput(false).build()
        val action = Notification.Action.Builder(android.R.drawable.ic_menu_send, "Reply PING", pending).addRemoteInput(input).build()
        val style = Notification.MessagingStyle("Fit3 probe").setConversationTitle("Probe PING gen $gen rev $rev")
            .addMessage("Probe gen $gen rev $rev. Reply PING from the band: logged only, no device is operated.", System.currentTimeMillis(), "Fit3 probe")
        return Notification.Builder(c, channel).setSmallIcon(R.drawable.ic_notification_band)
            .setContentTitle("Fit3 probe PING gen $gen rev $rev").setStyle(style).addAction(action).setOnlyAlertOnce(true)
            .setPriority(if (silent) Notification.PRIORITY_MIN else Notification.PRIORITY_DEFAULT).build()
    }

    private fun pending(c: Context, gen: Int, flags: Int): PendingIntent =
        PendingIntent.getBroadcast(c, ID, Intent(c, NoticeProbeReceiptReceiver::class.java).setAction(RECEIPT).putExtra("gen", gen),
            flags or PendingIntent.FLAG_MUTABLE)

    private fun active(c: Context) = c.getSystemService(NotificationManager::class.java).activeNotifications.any { it.id == ID }

    private fun log(c: Context, line: String) {
        val p = prefs(c)
        val all = (p.getString("log", "") ?: "").split("\n").filter { it.isNotEmpty() } + line
        p.edit().putString("log", all.takeLast(KEEP).joinToString("\n")).commit()
    }

    /** cmd: post | update | cancel | status | clear. Returns the text for the adb caller. */
    fun control(c: Context, cmd: String?, silent: Boolean): String {
        val p = prefs(c); val manager = c.getSystemService(NotificationManager::class.java)
        when (cmd) {
            "post" -> {   // a new PendingIntent: the earlier one is cancelled, so a reply for an older post can no longer be delivered
                val gen = p.getInt("gen", 0) + 1
                p.edit().putInt("gen", gen).putInt("rev", 1).putLong("post_ms", System.currentTimeMillis()).remove("cancel_ms").commit()
                manager.notify(ID, build(c, silent, gen, 1, pending(c, gen, PendingIntent.FLAG_CANCEL_CURRENT)))
                log(c, "${now()} POST gen=$gen silent=$silent")
            }
            "update" -> {  // the same notification id and PendingIntent, new text: the band gets another record with a new seq_id
                val gen = p.getInt("gen", 0); val rev = p.getInt("rev", 1) + 1
                if (gen == 0) return "post first"
                p.edit().putInt("rev", rev).commit()
                manager.notify(ID, build(c, silent, gen, rev, pending(c, gen, PendingIntent.FLAG_UPDATE_CURRENT)))
                log(c, "${now()} UPDATE gen=$gen rev=$rev silent=$silent")
            }
            "cancel" -> {
                manager.cancel(ID); p.edit().putLong("cancel_ms", System.currentTimeMillis()).commit()
                log(c, "${now()} CANCEL gen=${p.getInt("gen", 0)}")
            }
            "clear" -> { p.edit().remove("log").commit(); return "log cleared" }
            "status", null -> {}
            else -> return "unknown command $cmd (post|update|cancel|status|clear)"
        }
        return "gen=${p.getInt("gen", 0)} rev=${p.getInt("rev", 0)} active=${active(c)} receipts=${p.getInt("receipts", 0)}\n" + (p.getString("log", "") ?: "")
    }

    fun receipt(c: Context, intent: Intent) {
        val p = prefs(c)
        val reply = RemoteInput.getResultsFromIntent(intent)?.getCharSequence(INPUT)?.toString()
        val gen = intent.getIntExtra("gen", -1); val cur = p.getInt("gen", 0)
        val n = p.getInt("receipts", 0) + 1
        p.edit().putInt("receipts", n).commit()
        val cancel = p.getLong("cancel_ms", 0)
        log(c, "${now()} RECEIPT #$n reply=$reply fromGen=$gen currentGen=$cur rev=${p.getInt("rev", 0)} active=${active(c)}" +
            (if (cancel > 0) " cancelledAgo=${(System.currentTimeMillis() - cancel) / 1000}s" else "") +
            " sincePost=${(System.currentTimeMillis() - p.getLong("post_ms", 0)) / 1000}s")
        // The reply consumed the RemoteInput spinner on the phone; leave the notice as it is (the probe controls it).
    }
}

/** adb only (android.permission.DUMP): `am broadcast -n dev.fit3.home/.NoticeProbeControlReceiver -a dev.fit3.home.action.NOTICE_PROBE --es cmd post [--ez silent true]`. */
class NoticeProbeControlReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != NoticeProbe.CONTROL) return
        val text = try { NoticeProbe.control(context, intent.getStringExtra("cmd"), intent.getBooleanExtra("silent", false)) } catch (e: Exception) { "error: ${e.message}" }
        setResult(0, text, null)
    }
}

/** The PendingIntent target of the probe notice (not exported). */
class NoticeProbeReceiptReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) { if (intent.action == NoticeProbe.RECEIPT) NoticeProbe.receipt(context, intent) }
}
