package dev.fit3.home

import android.content.Context
import android.os.Handler
import android.os.Looper
import dev.fit3.home.map.RouteRequest

/**
 * The band apps' text commands (Map GPS ON/OFF and route requests, Photo, WhatsApp viewer). They arrive as `F3C2` BLE frames
 * ([BleCommands.parseText]) or, from an older band app, as a reply to the link notification ([ReplyReceiver]); both run the same
 * handlers. Home controls labels are not handled here.
 */
object BandTextCommands {
    private val main = Handler(Looper.getMainLooper())

    /** Runs [text] on the main thread (the handlers were written for a broadcast receiver there); returns whether the text was one of these commands. */
    fun dispatch(context: Context, text: String): Boolean {
        if (!claims(text)) return false
        val app = context.applicationContext
        main.post { runCatching { dispatchNow(app, text) }.onFailure { android.util.Log.w("BandText", "handler failed: ${it.javaClass.simpleName}") } }
        return true
    }

    /** Whether [text] belongs to this dispatcher (a valid or malformed Map, Photo or WhatsApp text), so it never falls through to the Home labels. */
    fun claims(text: String): Boolean = Notifications.isGpsOn(text) || Notifications.isGpsOff(text) || RouteRequest.claims(text) ||
        text == Notifications.PHOTO_OPEN || text == Notifications.PHOTO_CLOSE || text.startsWith(Notifications.WA_PHOTO) || text.startsWith(Notifications.NTFY_PHOTO) || text.startsWith(Notifications.NTFY_LIST) ||
        Notifications.isPhoto(text) || Notifications.isPhotoNew(text)

    /** Runs the handler on the calling thread; false when [text] is not one of these commands. */
    fun dispatchNow(context: Context, text: String): Boolean {
        when {
            Notifications.isGpsOn(text) -> GpsRequest.handle(context)
            Notifications.isGpsOff(text) -> GpsRequest.stop(context)
            RouteRequest.claims(text) -> RouteRequests.handle(context, text)
            text == Notifications.PHOTO_OPEN -> PhotoWarm.open(context)
            text == Notifications.PHOTO_CLOSE -> PhotoWarm.close(context)
            text.startsWith(Notifications.WA_PHOTO) ->
                Notifications.whatsAppPhotoRequest(text)?.let { PhotoRequests.handle(context, whatsAppTime = it.time, whatsAppTitleHash = it.titleHash, whatsAppTextHash = it.textHash) }
            text.startsWith(Notifications.NTFY_LIST) -> Notifications.ntfyListNonce(text)?.let { NtfyPhotoRequests.handleList(context, it) }
            text.startsWith(Notifications.NTFY_PHOTO) -> Notifications.ntfyPhotoRequest(text)?.let { NtfyPhotoRequests.handle(context, it) }
            Notifications.isPhoto(text) -> PhotoRequests.handle(context, size = Notifications.photoSize(text))
            Notifications.isPhotoNew(text) -> PhotoRequests.handle(context, newOnly = true, size = Notifications.photoSize(text))
            else -> return false
        }
        return true
    }
}
