package dev.fit3.home

import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.ComponentName
import android.content.ContentUris
import android.content.Context
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Matrix
import android.net.Uri
import android.os.Build
import android.provider.MediaStore
import java.util.concurrent.atomic.AtomicBoolean

/**
 * The band Photo app's request (docs/photo-app.md): the reply "PHOTO" to the companion notice starts [PhotoJob], which takes the newest
 * DCIM/Camera picture, prepares it for the band screen ([PhotoFrame]) and writes it into the next of ten slot files photo<N>.bin, then the status photost.bin (both in [PhotoFrame.DIR]), in one band session.
 * One request at a time: a reply while one is running is dropped (the band's own request is still open and gets that answer).
 * The request may end in " 0", " 1" or " 2" (the band's size button: small, normal, large), which beats the setting. "PHOTO NEW" (sent right after the band fired the phone's shutter) waits up to [NEW_WAIT_MS] for a picture taken after the request and
 * answers [PhotoFrame.Code.NOT_NEW] when none came: the shutter message has no answer, so the saved picture is the only evidence.
 */
object PhotoRequests {
    private const val JOB_ID = 125
    private const val PREFS = "photo-status"
    private const val KEY_SIZE = "photo_size"
    val running = AtomicBoolean(false)
    private var executing = false
    /** A request older than this no longer blocks a new one (a job the system never ran). */
    private const val STALE_MS = 120_000L
    @Volatile private var startedAt = 0L
    @Volatile var lastResult: String = ""
    /** "PHOTO NEW": wall-clock ms a picture must be taken at or after (0: any picture). Set by [handle], read by the job. */
    @Volatile private var since = 0L
    /** The size the band asked for in its request (PhotoFrame.SIZE_*), or null: the "Photo size" setting. Set by [handle], read by the job. */
    @Volatile private var asked: Int? = null
    /** Non-null only for the viewer's exact WhatsApp message-time request. */
    @Volatile private var whatsAppTime: Long? = null
    @Volatile private var whatsAppTitleHash: Long? = null
    @Volatile private var whatsAppTextHash: Long? = null
    /** The shutter went out before the reply; the phone's and band's clocks are not involved, only this slack for the reply's delay. */
    private const val NEW_SLACK_MS = 3_000L
    private const val NEW_WAIT_MS = 15_000L
    private const val NEW_POLL_MS = 500L

    fun permission(): String = AppPermissions.photoPermission(Build.VERSION.SDK_INT)
    fun allowed(context: Context) = context.checkSelfPermission(permission()) == PackageManager.PERMISSION_GRANTED

    @Synchronized fun handle(context: Context, newOnly: Boolean = false, size: Int? = null, whatsAppTime: Long? = null, whatsAppTitleHash: Long? = null, whatsAppTextHash: Long? = null) {
        val now = android.os.SystemClock.elapsedRealtime()
        if (running.get() && (executing || now - startedAt < STALE_MS)) return
        running.set(true); startedAt = now
        asked = size
        this.whatsAppTime = whatsAppTime
        this.whatsAppTitleHash = whatsAppTitleHash; this.whatsAppTextHash = whatsAppTextHash
        since = if (newOnly) System.currentTimeMillis() - NEW_SLACK_MS else 0L
        val scheduler = context.getSystemService(JobScheduler::class.java)
        fun job(expedited: Boolean) = JobInfo.Builder(JOB_ID, ComponentName(context, PhotoJob::class.java)).apply { if (expedited && Build.VERSION.SDK_INT >= 31) setExpedited(true) }.build()
        // Expedited when the quota allows (starts at once); a plain job otherwise.
        val queued = runCatching { scheduler.schedule(job(true)) }.recoverCatching { scheduler.schedule(job(false)) }.getOrDefault(JobScheduler.RESULT_FAILURE)
        if (queued != JobScheduler.RESULT_SUCCESS) running.set(false)
    }

    @Synchronized fun beginJob(): Boolean {
        if (!running.get() || executing) return false
        executing = true
        return true
    }
    @Synchronized fun finishJob() { executing = false; running.set(false) }

    /** The ring of kept pictures: the number of pictures ever stored and the newest slot (the next one goes to the slot after it). */
    @Synchronized fun ring(context: Context): Pair<Int, Int> {
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        return prefs.getInt("kept", 0) to prefs.getInt("newest", PhotoFrame.SLOTS - 1)
    }
    /** Camera MediaStore IDs and WhatsApp provider URIs need distinct, stable identities. */
    private fun key(uri: Uri, size: Int, quality: Int): String = if (uri.authority == MediaStore.AUTHORITY) "jpeg2:${ContentUris.parseId(uri)}:$size:$quality" else {
        val hash = java.security.MessageDigest.getInstance("SHA-256").digest(uri.toString().toByteArray()).joinToString("") { "%02x".format(it) }
        "uri2:$hash:$size:$quality"
    }
    @Synchronized fun isNewestKept(context: Context, uri: Uri, size: Int, quality: Int): Boolean {
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        return prefs.getInt("kept", 0) > 0 && prefs.getString("newest_key", null) == key(uri, size, quality)
    }
    @Synchronized fun stored(context: Context, key: String?): Pair<Int, Int> {
        val (kept, newest) = ring(context)
        val slot = (newest + 1) % PhotoFrame.SLOTS
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putInt("kept", minOf(kept + 1, PhotoFrame.SLOTS)).putInt("newest", slot).putString("newest_key", key).commit()
        return slot to minOf(kept + 1, PhotoFrame.SLOTS)
    }

    @Synchronized fun nextSeq(context: Context): Int {
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val s = PhotoFrame.nextSeq(prefs.getInt("seq", 0))
        prefs.edit().putInt("seq", s).commit()
        return s
    }

    /** The "Photo size sent to the band" setting ([PhotoFrame.SIZE_SMALL] 128 x 201, [PhotoFrame.SIZE_NORMAL] 256 x 402 (default), [PhotoFrame.SIZE_LARGE] 512 x 804): used when the band's request names no size. */
    fun size(context: Context): Int = context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getInt(KEY_SIZE, PhotoFrame.SIZE_NORMAL).coerceIn(PhotoFrame.SIZE_SMALL, PhotoFrame.SIZE_LARGE)
    fun setSize(context: Context, size: Int) { context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putInt(KEY_SIZE, size).apply() }


    /** The newest picture the camera saved (DCIM/Camera), or null; with [sinceMs] > 0 only one taken at or after it ([PhotoFrame.isNew]). */
    fun latest(context: Context, sinceMs: Long = 0L): Uri? {
        val uri = MediaStore.Images.Media.EXTERNAL_CONTENT_URI
        val (where, args) = if (Build.VERSION.SDK_INT >= 29) "${MediaStore.Images.Media.RELATIVE_PATH} LIKE ?" to arrayOf("DCIM/Camera/%")
            else "${MediaStore.Images.Media.BUCKET_DISPLAY_NAME} = ?" to arrayOf("Camera")
        context.contentResolver.query(uri, arrayOf(MediaStore.Images.Media._ID, MediaStore.Images.Media.DATE_TAKEN, MediaStore.Images.Media.DATE_ADDED), where, args,
            "${MediaStore.Images.Media.DATE_ADDED} DESC, ${MediaStore.Images.Media._ID} DESC")?.use { c ->
            if (c.moveToFirst() && (sinceMs <= 0 || PhotoFrame.isNew(c.getLong(1), c.getLong(2), sinceMs))) return ContentUris.withAppendedId(uri, c.getLong(0))
        }
        return null
    }

    /** The picture upright (EXIF orientation applied), decoded at no less than the fit box (then scaled down with filtering). */
    private fun decode(context: Context, uri: Uri, size: Int): Bitmap {
        val boxH = PhotoFrame.boxH(size); val boxW = PhotoFrame.boxW(size)
        fun sample(w: Int, h: Int): Int { var s = 1; while (maxOf(w, h) / (s * 2) >= boxH && minOf(w, h) / (s * 2) >= boxW) s *= 2; return s }
        if (Build.VERSION.SDK_INT >= 28) {
            val src = android.graphics.ImageDecoder.createSource(context.contentResolver, uri)
            return android.graphics.ImageDecoder.decodeBitmap(src) { d, info, _ ->
                d.allocator = android.graphics.ImageDecoder.ALLOCATOR_SOFTWARE
                d.setTargetSampleSize(sample(info.size.width, info.size.height))
            }
        }
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        context.contentResolver.openInputStream(uri)!!.use { BitmapFactory.decodeStream(it, null, bounds) }
        val opts = BitmapFactory.Options().apply { inSampleSize = sample(bounds.outWidth, bounds.outHeight) }
        val bmp = context.contentResolver.openInputStream(uri)!!.use { BitmapFactory.decodeStream(it, null, opts) } ?: error("undecodable")
        val degrees = context.contentResolver.query(uri, arrayOf(MediaStore.Images.Media.ORIENTATION), null, null, null)?.use { if (it.moveToFirst()) it.getInt(0) else 0 } ?: 0
        return if (degrees % 360 == 0) bmp else Bitmap.createBitmap(bmp, 0, 0, bmp.width, bmp.height, Matrix().apply { postRotate(degrees.toFloat()) }, true)
    }

    /** The slot file bytes for [uri]. */
    fun frame(context: Context, uri: Uri, seq: Int, size: Int = size(context), quality: Int = PhotoQuality.get(context)): ByteArray {
        val upright = decode(context, uri, size)
        android.util.Log.i("Photo", "seq=$seq URI decoded dimensions=${upright.width}x${upright.height}")
        return frameBitmap(upright, seq, size, quality)
    }

    /** The slot file bytes for an already decoded, upright picture (also the ntfy viewer's route, [NtfyPhotoRequests]). */
    fun frameBitmap(upright: Bitmap, seq: Int, size: Int = PhotoFrame.SIZE_NORMAL, quality: Int): ByteArray {
        val fit = PhotoFrame.fit(upright.width, upright.height, size)
        val w = if (fit.rotate) fit.h else fit.w; val h = if (fit.rotate) fit.w else fit.h
        val scaled = Bitmap.createScaledBitmap(upright, w, h, true)
        val px = IntArray(w * h); scaled.getPixels(px, 0, w, 0, 0, w, h)
        val turned = if (fit.rotate) PhotoFrame.rotateCw(px, w, h) else px
        val fw = if (fit.rotate) h else w; val fh = if (fit.rotate) w else h
        val palette = PhotoFrame.quantize(turned, fw, fh).palette
        val image = Bitmap.createBitmap(turned, fw, fh, Bitmap.Config.ARGB_8888)
        val jpeg = try {
            PhotoFrame.boundedJpeg(quality) { quality ->
                val out = java.io.ByteArrayOutputStream()
                check(image.compress(Bitmap.CompressFormat.JPEG, quality, out)) { "JPEG compression failed" }
                out.toByteArray()
            }
        } finally { image.recycle() }
        return PhotoFrame.encodeJpeg(seq, if (fit.rotate) PhotoFrame.FLAG_ROTATED else 0, fw, fh, palette, jpeg)
    }

    /** One request, start to end, on the job's worker thread. Returns a line for the companion's Photo card. */
    fun run(context: Context): String {
        val seq = nextSeq(context)
        val sinceMs = since
        val messageTime = whatsAppTime
        val titleHash = whatsAppTitleHash; val textHash = whatsAppTextHash
        val size = asked ?: size(context)
        val quality = PhotoQuality.get(context)
        val whatsapp = messageTime != null
        android.util.Log.i("Photo", "seq=$seq request source=${if (whatsapp) "whatsapp" else "camera"} shutter=${sinceMs > 0} size=$size")
        var data: ByteArray? = null
        var pictureKey: String? = null
        val code = when {
            !whatsapp && !allowed(context) -> PhotoFrame.Code.PERMISSION
            whatsapp && !WhatsAppPhotos.enabled(context) -> PhotoFrame.Code.PERMISSION
            else -> {
                var uri = if (messageTime != null && titleHash != null && textHash != null) WhatsAppPhotos.atTimeWithHints(messageTime, titleHash, textHash) else if (messageTime != null) WhatsAppPhotos.uniqueAtTime(messageTime) else runCatching { latest(context, sinceMs) }.getOrNull()
                if (sinceMs > 0) {                                     // the camera may still be saving: wait for it
                    val end = android.os.SystemClock.elapsedRealtime() + NEW_WAIT_MS
                    while (uri == null && android.os.SystemClock.elapsedRealtime() < end) {
                        Thread.sleep(NEW_POLL_MS); uri = runCatching { latest(context, sinceMs) }.getOrNull()
                    }
                }
                if (uri == null) {
                    android.util.Log.i("Photo", "seq=$seq no image selected")
                    (if (sinceMs > 0) PhotoFrame.Code.NOT_NEW else PhotoFrame.Code.NO_PHOTO)
                } else {
                    pictureKey = key(uri, size, quality)
                    // The hash identifies the selected URI without logging message content or the URI itself.
                    val id = java.security.MessageDigest.getInstance("SHA-256").digest(uri.toString().toByteArray()).take(8).joinToString("") { "%02x".format(it) }
                    android.util.Log.i("Photo", "seq=$seq selected uri_id=$id authority=${uri.authority}")
                    if (!whatsapp && isNewestKept(context, uri, size, quality)) {
                        android.util.Log.i("Photo", "seq=$seq image already in newest band slot; no image write")
                        PhotoFrame.Code.SAME
                    } else runCatching { frame(context, uri, seq, size, quality) }.fold({
                        data = it
                        android.util.Log.i("Photo", "seq=$seq encoded bytes=${it.size}")
                        PhotoFrame.Code.OK
                    }, {
                        android.util.Log.w("Photo", "seq=$seq URI read or encoding failed: ${it.javaClass.simpleName}")
                        PhotoFrame.Code.DECODE
                    })
                }
            }
        }
        // The band shows its own "allow" message; the phone asks too (notification, plus the pop-up while the app is on screen).
        if (code == PhotoFrame.Code.PERMISSION) PermissionPrompt.ask(context, if (whatsapp) AppPermissions.Need.NOTIFICATION_ACCESS else AppPermissions.Need.PHOTOS,
            if (whatsapp) R.string.perm_notice_notification_access else R.string.perm_notice_photos)
        val t0 = android.os.SystemClock.elapsedRealtime()
        // The ring advances only when the picture is delivered: a failed transfer must not leave a slot counted that was never written.
        val (kept0, newest0) = ring(context)
        val slot = (newest0 + 1) % PhotoFrame.SLOTS     // camera pictures only: a WhatsApp picture goes to its own file and never enters the ring the Photo app steps through
        return try {
            // Inside the warm session when the Photo app holds one open ([PhotoWarm]): no connect. Otherwise its own session (the wait covers a warm session still connecting).
            BandLink.use(context, timeoutMs = 90_000, lockWaitMs = 25_000, who = "Photo", viaHolder = true, key = "photo") { f ->
                if (data != null) {
                    f.write(if (whatsapp) PhotoFrame.WHATSAPP_PHOTO_PATH else PhotoFrame.path(slot), data!!) { _, _ -> BandLink.activity() }
                    android.util.Log.i("Photo", "seq=$seq image write completed slot=${if (whatsapp) "whatsapp" else slot.toString()} bytes=${data!!.size}")
                    val count = if (whatsapp) 0 else stored(context, pictureKey).second
                    val status = if (messageTime != null) PhotoFrame.whatsAppStatus(seq, code, 0, 0, messageTime) else PhotoFrame.status(seq, code, slot, count)
                    f.write(if (messageTime != null) PhotoFrame.WHATSAPP_STATUS_PATH else PhotoFrame.STATUS_PATH, status)
                } else {
                    val newest = newest0.coerceIn(0, PhotoFrame.SLOTS - 1)
                    val status = if (messageTime != null) PhotoFrame.whatsAppStatus(seq, code, 0, 0, messageTime) else PhotoFrame.status(seq, code, newest, kept0)
                    f.write(if (messageTime != null) PhotoFrame.WHATSAPP_STATUS_PATH else PhotoFrame.STATUS_PATH, status)
                }
            }
            android.util.Log.i("Photo", "seq=$seq status write completed code=$code")
            val detail = if (whatsapp) when (code) {
                PhotoFrame.Code.PERMISSION -> " (enable notification access)"
                PhotoFrame.Code.NO_PHOTO -> " (no active WhatsApp image, or listener not connected)"
                PhotoFrame.Code.DECODE -> " (WhatsApp image unavailable or unreadable)"
                else -> ""
            } else ""
            "$code$detail" + (data?.let { ", ${it.size} bytes in ${(android.os.SystemClock.elapsedRealtime() - t0) / 100 / 10.0} s" } ?: "")
        } catch (e: Exception) {
            android.util.Log.w("Photo", "seq=$seq transfer failed: ${e.javaClass.simpleName}")
            "$code, not delivered: ${e.message}"
        }
    }
}

class PhotoJob : JobService() {
    private companion object { val worker: java.util.concurrent.ExecutorService = java.util.concurrent.Executors.newSingleThreadExecutor { r -> Thread(r, "photo").apply { isDaemon = true } } }
    override fun onStartJob(params: JobParameters): Boolean {
        if (!PhotoRequests.beginJob()) return false
        try { worker.submit {
            try { PhotoRequests.lastResult = PhotoRequests.run(applicationContext) }
            catch (e: Exception) { PhotoRequests.lastResult = "failed: ${e.message}" }
            finally { PhotoRequests.finishJob(); jobFinished(params, false) }
        } } catch (_: java.util.concurrent.RejectedExecutionException) { PhotoRequests.finishJob(); return false }
        return true
    }
    override fun onStopJob(params: JobParameters): Boolean = false
}
