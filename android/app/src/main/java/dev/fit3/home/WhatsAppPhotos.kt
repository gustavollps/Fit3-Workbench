package dev.fit3.home

import android.app.Notification
import android.app.Person
import android.content.ComponentName
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.drawable.Icon
import android.net.Uri
import android.os.Build
import android.os.Parcelable
import android.provider.Settings
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification

/** A notification URI is used only while the corresponding WhatsApp notification is active. Also feeds [CallNameLink] and [CallNotice] with incoming calls of WhatsApp and the phone app. */
class WhatsAppPhotos : NotificationListenerService() {
    companion object {
        @Volatile private var connected: WhatsAppPhotos? = null

        fun enabled(context: Context): Boolean {
            val component = ComponentName(context, WhatsAppPhotos::class.java)
            val enabled = Settings.Secure.getString(context.contentResolver, "enabled_notification_listeners").orEmpty()
            return enabled.split(':').any { ComponentName.unflattenFromString(it) == component }
        }

        /** Resolve against the live notification; the caller must supply verified Android identity. */
        fun exact(notificationKey: String, messageTime: Long): Uri? = select { WhatsAppPhotoSelection.exact(it, notificationKey, messageTime) }

        /** Only one active WhatsApp image message may have this timestamp. */
        fun uniqueAtTime(messageTime: Long): Uri? = select { WhatsAppPhotoSelection.uniqueAtTime(it, messageTime) }

        fun atTimeWithHints(time: Long, titleHash: Long, textHash: Long): Uri? =
            select { WhatsAppPhotoSelection.atTimeWithHints(it, time, titleHash, textHash) }

        /** Latest image message in active individual conversation notifications, never a guessed file. */
        fun latest(): Uri? = select { WhatsAppPhotoSelection.latest(it) }

        /**
         * The picture of an active ntfy notification (BigPictureStyle: `EXTRA_PICTURE`, or the offloaded `EXTRA_PICTURE_ICON`), chosen by [NtfySelection].
         * Null when no such notification is active or the picture cannot be loaded. Call off the main thread.
         */
        fun ntfyPicture(timeMs: Long, titleHash: Long?, textHash: Long?): Bitmap? {
            val listener = connected ?: return null
            return runCatching {
                val items = listener.activeNotifications.asSequence().filter { it.packageName == NtfySelection.PACKAGE }.mapNotNull { st ->
                    val x = st.notification.extras
                    val pic: Bitmap? = (x.getParcelable<Bitmap>(Notification.EXTRA_PICTURE))
                        ?: x.getParcelable<Icon>(Notification.EXTRA_PICTURE_ICON)?.let { drawableBitmap(it.loadDrawable(listener)) }
                    pic?.let { NtfySelection.Candidate(st.notification.`when`, x.getCharSequence(Notification.EXTRA_TITLE)?.toString(), x.getCharSequence(Notification.EXTRA_TEXT)?.toString(), it) }
                }
                NtfySelection.resolve(items, timeMs, titleHash, textHash)
            }.getOrNull()
        }

        /** The ntfy notifications active now (group summaries left out), or null without notification access. Call off the main thread. */
        fun ntfyLive(): List<NtfyLive.Entry>? {
            val listener = connected ?: return null
            return runCatching {
                listener.activeNotifications.filter { it.packageName == NtfySelection.PACKAGE && it.notification.flags and Notification.FLAG_GROUP_SUMMARY == 0 }.map { st ->
                    val x = st.notification.extras
                    NtfyLive.Entry(st.notification.`when`, x.getCharSequence(Notification.EXTRA_TITLE)?.toString(), x.getCharSequence(Notification.EXTRA_TEXT)?.toString(),
                        x.containsKey(Notification.EXTRA_PICTURE) && x.get(Notification.EXTRA_PICTURE) != null || x.containsKey(Notification.EXTRA_PICTURE_ICON) && x.get(Notification.EXTRA_PICTURE_ICON) != null)
                }
            }.getOrNull()
        }

        private fun drawableBitmap(d: android.graphics.drawable.Drawable?): Bitmap? {
            d ?: return null
            val w = d.intrinsicWidth; val h = d.intrinsicHeight
            if (w <= 0 || h <= 0) return null
            return Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888).also { d.setBounds(0, 0, w, h); d.draw(Canvas(it)) }
        }

        private fun select(resolve: (Sequence<WhatsAppPhotoSelection.Candidate<Uri>>) -> Uri?): Uri? {
            val listener = connected ?: return null
            return runCatching {
                val candidates = listener.activeNotifications.asSequence()
                    .filter { it.packageName == "com.whatsapp" || it.packageName == "com.whatsapp.w4b" }
                    .flatMap { status ->
                    val bundles = status.notification.extras.getParcelableArray(Notification.EXTRA_MESSAGES)
                    Notification.MessagingStyle.Message.getMessagesFromBundleArray(bundles).asSequence().map { msg ->
                        if (msg.dataMimeType?.startsWith("image/") == true && msg.dataUri?.scheme == "content") {
                            val keyHash = java.security.MessageDigest.getInstance("SHA-256").digest(status.key.toByteArray()).take(8).joinToString("") { "%02x".format(it) }
                            android.util.Log.i("Photo", "notification_key_id=$keyHash notification_when=${status.notification.`when`} post_time=${status.postTime} image_message_time=${msg.timestamp}")
                        }
                        WhatsAppPhotoSelection.Candidate(status.packageName, status.notification.flags and Notification.FLAG_GROUP_SUMMARY != 0,
                            msg.dataMimeType, msg.dataUri?.scheme == "content", msg.timestamp, msg.dataUri,
                            status.key,
                            listOfNotNull(status.notification.extras.getCharSequence(Notification.EXTRA_TITLE)?.toString(),
                                status.notification.extras.getCharSequence(Notification.EXTRA_CONVERSATION_TITLE)?.toString()).distinct(), msg.text?.toString())
                    }
                }
                resolve(candidates)
            }.getOrNull()
        }
    }

    override fun onListenerConnected() {
        connected = this
        // A call may already be ringing when the listener (re)connects.
        runCatching {
            val sources = activeNotifications.filter(::callSource)
            CallNotice.onConnected(sources.map { it.key }.toSet())
            sources.forEach(::callPosted)
        }
    }
    override fun onListenerDisconnected() { if (connected === this) connected = null; callsGone() }
    override fun onDestroy() { if (connected === this) connected = null; callsGone(); super.onDestroy() }
    private fun callsGone() { CallNameLink.onDisconnected(this); CallNotice.onDisconnected(this) }

    override fun onNotificationPosted(sbn: StatusBarNotification?) {
        if (sbn == null || !callSource(sbn)) return
        runCatching { callPosted(sbn) }
    }

    override fun onNotificationRemoved(sbn: StatusBarNotification?) {
        if (sbn == null || !callSource(sbn)) return
        runCatching { CallCapture.shared.ended(sbn.key); CallNameLink.onRemoved(this, sbn.key); CallNotice.onRemoved(this, sbn.key) }
    }

    private fun callSource(sbn: StatusBarNotification) = WhatsAppCallSelection.isWhatsApp(sbn.packageName) || phoneApp(sbn)
    /** The phone's own call notification: a known phone app, or the default one for a notification marked as a call. */
    private fun phoneApp(sbn: StatusBarNotification) = WhatsAppCallSelection.isPhone(sbn.packageName) ||
        (sbn.notification.category == Notification.CATEGORY_CALL && !WhatsAppCallSelection.isWhatsApp(sbn.packageName) &&
            runCatching { getSystemService(android.telecom.TelecomManager::class.java).defaultDialerPackage }.getOrNull() == sbn.packageName)

    private fun callPosted(sbn: StatusBarNotification) {
        if (!PhoneCalls.wanted(this)) return
        // With its permissions granted, the call-state broadcast covers phone calls: one source per call.
        if (phoneApp(sbn) && PhoneCalls.allowed(this)) return
        val call = incomingCall(sbn)
        CallNameLink.onSource(this, sbn.key, call)     // first: the band's call page is waiting
        CallNotice.onSource(this, sbn.key, call)
    }

    /** The incoming call a notification describes, or null. The message text is never read. */
    private fun incomingCall(sbn: StatusBarNotification): WhatsAppCallSelection.Input? {
        val n = sbn.notification
        val x = n.extras
        @Suppress("DEPRECATION")
        val base = WhatsAppCallSelection.Input(sbn.packageName, sbn.key, n.category, x.get("android.callType") as? Int, n.fullScreenIntent != null, phone = phoneApp(sbn))
        if (!WhatsAppCallSelection.isIncoming(base)) { CallCapture.shared.seen(base, System.currentTimeMillis()); return null }
        var person: String? = null
        var people: String? = null
        // android.app.Person exists from API 28; older systems only have the title. A failure here must not lose the title.
        if (Build.VERSION.SDK_INT >= 28) {
            @Suppress("DEPRECATION")
            person = runCatching { (x.get("android.callPerson") as? Person)?.name?.toString() }.getOrNull()
            @Suppress("DEPRECATION")
            people = runCatching { (x.getParcelableArrayList<Parcelable>(Notification.EXTRA_PEOPLE_LIST)?.firstOrNull() as? Person)?.name?.toString() }.getOrNull()
        }
        return base.copy(personName = person, title = x.getCharSequence(Notification.EXTRA_TITLE)?.toString(), peopleName = people)
            .also { CallCapture.shared.seen(it, System.currentTimeMillis()) }
    }
}
