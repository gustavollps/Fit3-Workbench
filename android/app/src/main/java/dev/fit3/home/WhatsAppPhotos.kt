package dev.fit3.home

import android.app.Notification
import android.content.ComponentName
import android.content.Context
import android.net.Uri
import android.provider.Settings
import android.service.notification.NotificationListenerService

/** A notification URI is used only while the corresponding WhatsApp notification is active. */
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

    override fun onListenerConnected() { connected = this }
    override fun onListenerDisconnected() { if (connected === this) connected = null }
    override fun onDestroy() { if (connected === this) connected = null; super.onDestroy() }
}
