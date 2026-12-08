package dev.fit3.home

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import dev.fit3.home.map.GpxRoute
import dev.fit3.home.map.HttpLinkClient
import dev.fit3.home.map.MapsImport
import dev.fit3.home.map.MapsLinkException
import dev.fit3.home.map.RoutingProvider
import java.util.concurrent.CopyOnWriteArrayList

/** Process-owned route import; no Activity is retained while the work runs. */
object RouteImportJob {
    data class State(val running: Boolean = false, val progress: String = "", val error: String? = null, val revision: Int = 0)
    @Volatile var state = State(); private set
    val listeners = CopyOnWriteArrayList<() -> Unit>()
    private fun update(value: State) { state = value; listeners.forEach { runCatching { it() } } }

    @Synchronized private fun begin(context: Context): Boolean {
        if (state.running) return false
        update(state.copy(running = true, progress = context.getString(R.string.map_link_working), error = null))
        return true
    }
    private fun finish(error: String? = null, changed: Boolean = false) {
        update(State(error = error, revision = state.revision + if (changed) 1 else 0))
    }
    fun link(context: Context, text: String) {
        val app = context.applicationContext
        if (text.isBlank()) { if (!state.running) finish(app.getString(R.string.map_link_empty)); return }
        if (!begin(app)) return
        Thread({
            try {
                val settings = RouteSettings(app)
                val provider = settings.provider
                val result = MapsImport(HttpLinkClient(), if (provider == RoutingProvider.GOOGLE) settings.routesKey() else "", { message ->
                    update(state.copy(progress = message))
                }, provider = provider).run(text)
                MapStore(app).saveRoute(result.gpx, result.name)
                finish(changed = true)
            } catch (e: MapsLinkException) {
                finish(e.message ?: app.getString(R.string.map_link_failed, e.javaClass.simpleName))
            } catch (e: Exception) {
                finish(app.getString(R.string.map_link_failed, "${e.javaClass.simpleName}: ${e.message}"))
            }
        }, "map-link").start()
    }
    fun file(context: Context, uri: Uri) {
        val app = context.applicationContext
        if (!begin(app)) return
        Thread({
            try {
                val bytes = app.contentResolver.openInputStream(uri)?.use { input ->
                    val out = java.io.ByteArrayOutputStream(); val buf = ByteArray(16 * 1024); var total = 0
                    while (true) { val n = input.read(buf); if (n < 0) break; total += n; if (total > 30 shl 20) throw java.io.IOException("file larger than 30 MB"); out.write(buf, 0, n) }
                    out.toByteArray()
                } ?: throw java.io.IOException("could not open the file")
                val text = String(bytes, Charsets.UTF_8)
                GpxRoute.parse(text)
                val name = runCatching {
                    app.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { if (it.moveToFirst()) it.getString(0) else null }
                }.getOrNull() ?: uri.lastPathSegment ?: "route"
                MapStore(app).saveRoute(text, name.removeSuffix(".gpx").removeSuffix(".GPX"))
                finish(changed = true)
            } catch (e: Exception) {
                finish(app.getString(R.string.map_read_failed, e.message ?: e.javaClass.simpleName))
            }
        }, "map-gpx").start()
    }
}
