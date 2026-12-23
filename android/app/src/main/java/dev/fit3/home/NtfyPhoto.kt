package dev.fit3.home

import android.content.Context
import java.util.concurrent.Executors

/**
 * `NTFY PHOTO <time> <titlehash8hex> <texthash8hex>` from the band's ntfy viewer (docs/band-data-paths.md, "ntfy viewer"). Finds the matching active
 * notification of the ntfy Android app and takes its picture ([WhatsAppPhotos.ntfyPicture]), converts it like every band picture ([PhotoRequests.frameBitmap])
 * and writes it to [PhotoFrame.NTFY_PHOTO_PATH], then the 16-byte status to [PhotoFrame.NTFY_STATUS_PATH].
 * Runs on one worker thread; a request that arrives while one runs is answered BUSY. No network, no service: the band's request is what wakes the companion.
 */
object NtfyPhotoRequests {
    private val worker = Executors.newSingleThreadExecutor { Thread(it, "ntfy-photo").also { t -> t.isDaemon = true } }
    private val busy = java.util.concurrent.atomic.AtomicBoolean(false)

    fun handle(context: Context, req: Notifications.WhatsAppPhotoRequest) {
        val app = context.applicationContext
        if (!busy.compareAndSet(false, true)) { worker.execute { status(app, PhotoFrame.Code.BUSY, req.time) }; return }
        worker.execute { try { run(app, req) } finally { busy.set(false) } }
    }

    /** `NTFY LIST`: write the notifications alive now to [PhotoFrame.NTFY_LIVE_PATH], carrying the request's nonce. Queued behind a running picture request. */
    fun handleList(context: Context, nonce: Int) {
        val app = context.applicationContext
        worker.execute {
            val entries = WhatsAppPhotos.ntfyLive()
            val data = NtfyLive.encode(nonce, entries ?: emptyList(), noAccess = entries == null)
            android.util.Log.i("Ntfy", "List request: live=${entries?.size}")
            runCatching { BandLink.use(app, timeoutMs = 30_000, lockWaitMs = 25_000, who = "Photo", viaHolder = true, key = "photo") { f -> f.write(PhotoFrame.NTFY_LIVE_PATH, data) } }
                .onFailure { android.util.Log.w("Ntfy", "List failed: ${it.javaClass.simpleName}") }
        }
    }

    private fun run(app: Context, req: Notifications.WhatsAppPhotoRequest) {
        val seq = PhotoRequests.nextSeq(app)
        val bmp = WhatsAppPhotos.ntfyPicture(req.time, req.titleHash, req.textHash)
        if (bmp == null) { status(app, PhotoFrame.Code.NO_PHOTO, req.time, seq); return }
        val data = runCatching { PhotoRequests.frameBitmap(bmp, seq, PhotoRequests.size(app), PhotoQuality.get(app)) }.getOrNull()
        if (data == null) { status(app, PhotoFrame.Code.DECODE, req.time, seq); return }
        runCatching {
            BandLink.use(app, timeoutMs = 90_000, lockWaitMs = 25_000, who = "Photo", viaHolder = true, key = "photo") { f ->
                f.write(PhotoFrame.NTFY_PHOTO_PATH, data) { _, _ -> BandLink.activity() }
                f.write(PhotoFrame.NTFY_STATUS_PATH, PhotoFrame.whatsAppStatus(seq, PhotoFrame.Code.OK, 0, 0, req.time))
            }
        }.onFailure { android.util.Log.w("Ntfy", "Transfer failed: ${it.javaClass.simpleName}") }
    }

    private fun status(app: Context, code: PhotoFrame.Code, time: Long, seq: Int = PhotoRequests.nextSeq(app)) {
        runCatching { BandLink.use(app, timeoutMs = 30_000, lockWaitMs = 25_000, who = "Photo", viaHolder = true, key = "photo") { f -> f.write(PhotoFrame.NTFY_STATUS_PATH, PhotoFrame.whatsAppStatus(seq, code, 0, 0, time)) } }
    }
}
