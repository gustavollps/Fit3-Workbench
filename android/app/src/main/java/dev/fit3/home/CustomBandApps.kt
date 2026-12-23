package dev.fit3.home

import java.io.File
import java.util.Base64
import org.json.JSONObject

/** Private, bounded imports; the embedded name remains the band's identity. */
object CustomBandApps {
    const val DIR = "custom-band-apps"
    private const val LIMIT = 16
    private fun fileName(name: String) = BandInstall.sha256(name.toByteArray(Charsets.UTF_8)) + ".json"

    fun decode(text: String): BandAppUpdates.Update? = try {
        val o = JSONObject(text)
        val data = Base64.getDecoder().decode(o.getString("data"))
        require(data.size in 1..BandAppUpdates.MAX_APP)
        val app = F3x.parse(data)
        val label = o.getString("label").trim(); val version = o.getString("version").trim()
        require(label.isNotEmpty() && label.length <= 64 && version.isNotEmpty() && version.length <= 64)
        val e = BandApps.Entry("custom-" + fileName(app.name).removeSuffix(".json") + ".f3x", app.name,
            data.size, BandInstall.sha256(data), BandApps.Kind.APP, version, bundled = false, customLabel = label)
        BandAppUpdates.Update(e, data)
    } catch (_: Exception) { null }

    fun load(dir: File, base: BandApps.Index): List<BandAppUpdates.Update> {
        if (base.problem != null) return emptyList()
        val known = base.entries.map { it.name }.toMutableSet()
        return dir.listFiles()?.sortedBy { it.name }?.take(LIMIT)?.mapNotNull { file ->
            if (!file.isFile || file.length() !in 1..BandAppUpdates.MAX_ENVELOPE.toLong()) return@mapNotNull null
            val u = runCatching { decode(file.readText()) }.getOrNull() ?: return@mapNotNull null
            if (file.name != fileName(u.entry.name) || !known.add(u.entry.name)) null else u
        } ?: emptyList()
    }

    private val VERSIONED_NAME = Regex("""-v(\d+(?:\.\d+){0,3}(?:-[A-Za-z0-9]+)?)(?: ?\(\d+\))?\.f3x$""", RegexOption.IGNORE_CASE)

    /**
     * The version in a file name of the form APPNAME-v1.5.f3x (also -v2, -v1.5.3, -v1.5-beta, and a "(1)" a download adds),
     * null for any other name or a version longer than a header stamp holds (10 characters).
     */
    fun versionFromFileName(name: String?): String? =
        name?.let { VERSIONED_NAME.find(it) }?.groupValues?.get(1)?.takeIf { it.length <= 10 }

    /** The Version field's start for an imported app: the version stamped in its header, else its file name's, else empty (typed by hand). */
    fun suggestedVersion(app: F3x.App, fileName: String?): String = app.version ?: versionFromFileName(fileName) ?: ""

    /** Deletes the saved copy of the custom app [name]; the band is not touched. */
    fun remove(dir: File, name: String) { File(dir, fileName(name)).delete() }

    fun publish(dir: File, base: BandApps.Index, data: ByteArray, label: String, version: String): BandApps.Entry {
        require(data.size in 1..BandAppUpdates.MAX_APP) { "App must be at most 64 KiB" }
        val text = JSONObject().put("data", Base64.getEncoder().encodeToString(data)).put("label", label).put("version", version).toString()
        val update = decode(text) ?: throw IllegalArgumentException("Invalid app, name or version")
        require(base.problem == null) { "App catalog is unavailable" }
        require(base.entries.none { it.name == update.entry.name && it.customLabel == null }) { "This app name belongs to the built-in catalog" }
        require(dir.isDirectory || dir.mkdirs()) { "Cannot create custom app storage" }
        val target = File(dir, fileName(update.entry.name))
        require(target.exists() || (dir.listFiles()?.count { it.name.endsWith(".json") } ?: 0) < LIMIT) { "Custom app library is full" }
        val tmp = File.createTempFile(".import-", ".tmp", dir)
        try {
            tmp.outputStream().use { it.write(text.toByteArray(Charsets.UTF_8)); it.fd.sync() }
            check(tmp.renameTo(target)) { "Could not save the app" }
        } finally { tmp.delete() }
        return update.entry
    }
}
