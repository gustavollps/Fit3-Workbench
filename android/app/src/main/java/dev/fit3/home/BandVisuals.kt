package dev.fit3.home

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.os.Handler
import android.os.Looper
import android.util.LruCache
import android.widget.ImageView
import java.lang.ref.WeakReference
import java.util.Locale
import java.util.WeakHashMap
import java.util.concurrent.Executors

/** Packaged illustrations of known apps. These do not represent the band's current screen. */
object BandVisuals {
    private val names = mapOf(
        "home controls" to "home_controls", "home_controls" to "home_controls",
        "map" to "map_app", "map_app" to "map_app", "to-do" to "todo", "todo" to "todo",
        "shortcuts" to "shortcuts", "sets timer" to "sets_timer", "sets_timer" to "sets_timer",
        "level" to "level", "counter" to "counter", "dice" to "dice",
        "tennis score" to "tennis", "tennis" to "tennis", "mars production" to "mars", "mars" to "mars",
        "photo" to "photo_app", "photo_app" to "photo_app", "music" to "music_app", "music_app" to "music_app",
        "storage manager" to "space_probe", "space probe" to "space_probe", "space_probe" to "space_probe",
        "whatsapp viewer" to "whatsapp_viewer", "whatsapp_viewer" to "whatsapp_viewer",
        "keyboard" to "kbd_app", "kbd_app" to "kbd_app",
        "reader" to "reader_app", "reader_app" to "reader_app"
    )
    private val tiles = setOf("home_controls", "todo", "shortcuts", "sets_timer", "level")
    private val cache = object : LruCache<String, Bitmap>(4 * 1024 * 1024) {
        override fun sizeOf(key: String, value: Bitmap) = value.allocationByteCount
    }
    private val loader = Executors.newSingleThreadExecutor()
    private val main = Handler(Looper.getMainLooper())
    // Accessed only on the UI thread. A weak key prevents a pending request retaining a view.
    private val requests = WeakHashMap<ImageView, Any>()

    private fun key(name: String?) = names[name?.trim()?.lowercase(Locale.ROOT)]

    /** True when a known packaged asset is available; false clears the view for a caller fallback. */
    fun appIcon(view: ImageView, name: String?): Boolean {
        val asset = key(name)?.let { "icon_$it" }
        if (asset != null) return show(view, asset)
        // The shortcuts and tile pickers can also contain catalogued test apps.
        // Their icons are available in the catalog even without a packaged preview.
        show(view, null)
        val ctx = view.context.applicationContext
        val entry = BandAppUpdates.load(ctx).index.entries.firstOrNull { it.name.equals(name?.trim(), ignoreCase = true) } ?: return false
        val bitmap = BandIcons.bitmap(ctx, entry) ?: return false
        view.setImageBitmap(bitmap)
        return true
    }
    // Apps without a distinct tile layout keep their full-screen layout when hosted.
    fun tilePreview(view: ImageView, name: String?): Boolean = show(view, key(name)?.let { if (it in tiles) "tile_$it" else "detail_$it" })
    fun detailPreview(view: ImageView, name: String?): Boolean = show(view, key(name)?.let { "detail_$it" })
    fun bandFrame(view: ImageView): Boolean = show(view, "band_frame")
    fun sceneIcon(view: ImageView, index: Int): Boolean = show(view, if (index in 0..14) "scene_$index" else null)

    private fun show(view: ImageView, name: String?): Boolean {
        val request = Any()
        requests[view] = request
        view.setImageDrawable(null)
        if (name == null) return false
        cache.get(name)?.let { view.setImageBitmap(it); return true }
        val assets = view.context.applicationContext.assets
        val target = WeakReference(view)
        loader.execute {
            val bitmap = cache.get(name) ?: runCatching {
                assets.open("band-visuals/$name.png").use { BitmapFactory.decodeStream(it) }
            }.getOrNull()?.also { cache.put(name, it) }
            main.post {
                target.get()?.let { image ->
                    if (requests[image] === request) image.setImageBitmap(bitmap)
                }
            }
        }
        return true
    }
}
