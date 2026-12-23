package dev.fit3.home

import dev.fit3.home.map.RouteRequest

import android.app.*
import android.content.*

object Notifications {
    const val CHANNEL = "fit3-controls"
    const val REPLY = "command"
    /** The exact reply the band's Map app sends to ask the phone to start the GPS feed. */
    const val GPS_ON = "GPS ON"
    /** Exact, case-sensitive match (the band sends this literal text). Pure, so it is unit-tested. */
    fun isGpsOn(text: String?): Boolean = text == GPS_ON
    const val GPS_OFF = "GPS OFF"
    fun isGpsOff(text: String?): Boolean = text == GPS_OFF
    /** The band's Photo app asks for the newest camera picture (watch/photofile.h PF_REQUEST). */
    const val PHOTO = "PHOTO"
    fun isPhoto(text: String?): Boolean = text == PHOTO || (text?.length == PHOTO.length + 2 && text.startsWith("$PHOTO ") && photoSize(text) != null)
    /** The same after the band fired the phone's shutter (PF_REQUEST_NEW): only a picture taken after the request may answer. */
    /** The Photo app opened (repeated every minute while it stays open) or closed: the companion keeps a warm band session meanwhile ([PhotoWarm]). */
    const val PHOTO_OPEN = "PHOTO OPEN"
    const val PHOTO_CLOSE = "PHOTO CLOSE"
    const val PHOTO_NEW = "PHOTO NEW"
    fun isPhotoNew(text: String?): Boolean = text == PHOTO_NEW || (text?.length == PHOTO_NEW.length + 2 && text.startsWith("$PHOTO_NEW ") && photoSize(text) != null)
    /** Viewer requests require an exact positive decimal message time, not a newest-image fallback. */
    const val WA_PHOTO = "WA PHOTO "
    data class WhatsAppPhotoRequest(val time: Long, val titleHash: Long? = null, val textHash: Long? = null)
    fun whatsAppPhotoRequest(text: String?): WhatsAppPhotoRequest? {
        if (text == null || !text.startsWith(WA_PHOTO)) return null
        val parts = text.substring(WA_PHOTO.length).split(' ')
        if (parts.size != 1 && parts.size != 3) return null
        val value = parts[0]
        if (value.isEmpty() || value.length > 19 || value.any { it !in '0'..'9' }) return null
        val time = value.toLongOrNull()?.takeIf { it > 0L } ?: return null
        if (parts.size == 1) return WhatsAppPhotoRequest(time)
        fun hash(s: String): Long? = s.takeIf { it.length == 8 && it.all { c -> c in '0'..'9' || c in 'a'..'f' } }?.toLongOrNull(16)
        return WhatsAppPhotoRequest(time, hash(parts[1]) ?: return null, hash(parts[2]) ?: return null)
    }
    /** `NTFY LIST <nonce as 4 hex digits>` from the ntfy viewer: ask for the notifications alive now. Returns the nonce the answer must carry. */
    const val NTFY_LIST = "NTFY LIST "
    fun ntfyListNonce(text: String?): Int? = text?.takeIf { it.startsWith(NTFY_LIST) }?.substring(NTFY_LIST.length)
        ?.takeIf { it.length == 4 && it.all { c -> c in '0'..'9' || c in 'a'..'f' } }?.toInt(16)
    /** `NTFY PHOTO <time> <titlehash8hex> <texthash8hex>` from the ntfy viewer: same shape as [WA_PHOTO] but the hashes are mandatory. */
    const val NTFY_PHOTO = "NTFY PHOTO "
    fun ntfyPhotoRequest(text: String?): WhatsAppPhotoRequest? {
        if (text == null || !text.startsWith(NTFY_PHOTO)) return null
        val parts = text.substring(NTFY_PHOTO.length).split(' ')
        if (parts.size != 3) return null
        return whatsAppPhotoRequest(WA_PHOTO + parts.joinToString(" "))
    }
    fun whatsAppPhotoTime(text: String?): Long? = whatsAppPhotoRequest(text)?.time
    /** Either request may end in " 0", " 1" or " 2": the picture size the band chose (small, normal, large; PhotoFrame.SIZE_*). Null: no size, the companion's setting applies. */
    fun photoSize(text: String?): Int? = text?.takeIf { it.length >= 2 && it[it.length - 2] == ' ' && (it.startsWith(PHOTO) || it.startsWith(PHOTO_NEW)) }?.last()?.digitToIntOrNull()?.takeIf { it in 0..2 }
    private const val PREFS = "band"
    /** The companion sends no result notices: the notification must stay
     *  (the band replies to it with its seq_id) and is never updated after a command, so the band is not buzzed. */
    const val TITLE = "Fit 3 Link"
    const val TEXT = ""
    /** The native watch app can only send a command as a reply to this notification, and dismissing it on the
     *  band also cancels it on the phone. So a dismissal reposts it (it alerts again), unless the user removed it
     *  in this app. At most RESTORE_LIMIT reposts per RESTORE_WINDOW_MS stop a dismiss/repost loop.
     *  Legacy route: current band apps send commands over the Band link (BLE), so this notice is opt-in (Settings), off by
     *  default. A new key on purpose: the old "controls_active" defaulted to true, and its stored value must not repost it. */
    private const val ACTIVE = "legacy_link_active"
    private const val RESTORES = "restores"
    const val RESTORE_LIMIT = 5
    const val RESTORE_WINDOW_MS = 60_000L
    fun active(context: Context) = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(ACTIVE, false)
    @Synchronized fun setActive(context: Context, on: Boolean) = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(ACTIVE, on).commit()
    /** Reposts still allowed: the recent ones inside the window, and whether one more fits. */
    fun allowRestore(history: List<Long>, now: Long): Pair<Boolean, List<Long>> {
        val recent = history.filter { now - it in 0 until RESTORE_WINDOW_MS }
        return if (recent.size < RESTORE_LIMIT) true to (recent + now) else false to recent
    }
    @Synchronized fun claimRestore(context: Context, now: Long): Boolean {
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val history = prefs.getString(RESTORES, "")!!.split(',').mapNotNull { it.toLongOrNull() }
        val (ok, kept) = allowRestore(history, now)
        prefs.edit().putString(RESTORES, kept.joinToString(",")).commit()
        return ok
    }
    /** Exact, case-sensitive match against the fixed band commands. */
    fun parse(text: String, request: Int): Command? {
        val index = Settings.commandLabels.indexOf(text)
        if (index < 0) return null
        return Command(Protocol.TRIGGER, index + 1, 0, request)
    }
    fun show(context: Context) {
        val labels = SettingsStore(context).load()?.labels ?: Settings.defaultLabels
        val manager = context.getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel(CHANNEL, "Fit 3 Companion", NotificationManager.IMPORTANCE_DEFAULT))
        val pending = PendingIntent.getBroadcast(context, 1, Intent(context, ReplyReceiver::class.java), PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE)
        val dismissed = PendingIntent.getBroadcast(context, 3, Intent(context, DismissReceiver::class.java), PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)
        setActive(context, true)
        val input = RemoteInput.Builder(REPLY).setLabel("Command").setAllowFreeFormInput(false).build()
        val action = Notification.Action.Builder(android.R.drawable.ic_menu_send, "", pending).addRemoteInput(input).setSemanticAction(Notification.Action.SEMANTIC_ACTION_REPLY).build()
        val style = Notification.MessagingStyle(TITLE).addMessage(Notification.MessagingStyle.Message(TEXT, System.currentTimeMillis(), android.app.Person.Builder().setName(TITLE).setIcon(NoticeIcons.contact(context)).build()))
        manager.notify(1, Notification.Builder(context, CHANNEL).setSmallIcon(R.drawable.ic_notification_band).setLargeIcon(NoticeIcons.contact(context)).setContentTitle(TITLE).setStyle(style).addAction(action).setOnlyAlertOnce(true).setDeleteIntent(dismissed).build())
    }
}
/** Reposts the band-link notification after it was dismissed (on the phone, or on the band, which cancels it on
 *  the phone too). Not after "Remove watch notification" (an app cancel sends no delete intent, and it clears the
 *  active flag). Reconciliation can schedule a later check; it makes no network request. */
class DismissReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        NoticeRecovery.reconcile(context)
    }
}
/** Reconciles notifications after boot or app update, after a local config import. */
class RestoreReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action !in setOf(Intent.ACTION_BOOT_COMPLETED, Intent.ACTION_MY_PACKAGE_REPLACED)) return
        // An upgrade from the gateway app may bundle the cloud config: import it once without opening the app.
        runCatching { Provisioning.applyIfNeeded(context) }
        NoticeRecovery.reconcile(context)
    }
}
class ReplyReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        // Isolated safe diagnostic: it must never fall through to scene dispatch.
        if (intent.action == BandProof.ACTION) { BandProof.receive(context, intent); return }
        val text = RemoteInput.getResultsFromIntent(intent)?.getCharSequence(Notifications.REPLY)?.toString() ?: return
        if (BandTextCommands.dispatchNow(context, text)) return   // Map, Photo, WhatsApp: same handlers as the BLE text frame
        val settings = SettingsStore(context).load() ?: return
        if (Notifications.parse(text, 1) == null) return
        val stamp = WorkAdmission.claim(context)
        if (stamp == null) return   // queue full (WorkAdmission.MAX_QUEUED): this press is dropped and the band times out
        val scheduler = context.getSystemService(android.app.job.JobScheduler::class.java)
        // Enqueue behind any commands already waiting (no cancel: that would drop them); stale ones expire in the job.
        val job = android.app.job.JobInfo.Builder(123, ComponentName(context, CommandJob::class.java))
            .setRequiredNetworkType(android.app.job.JobInfo.NETWORK_TYPE_ANY).build()
        val queued = scheduler.enqueue(job, android.app.job.JobWorkItem(Intent().putExtra("command", text).putExtra("issued", stamp).putExtra("revision", settings.revision).putExtra("request_id", java.util.UUID.randomUUID().toString())))
        // No notification update after a reply: the posted notification (and its seq_id) stays untouched.
        if (queued != android.app.job.JobScheduler.RESULT_SUCCESS) WorkAdmission.release(context, stamp)
    }
}
