package dev.fit3.home

import android.content.Context
import org.json.JSONObject

/**
 * Libraries and services on the band: files that are NOT hub apps. They live outside /user/hub/ (the Hub lists only /user/hub/aNN.f3x),
 * so they never appear in the Hub and use no Hub slot. The catalog below is the only list of files the PC may copy to the band with
 * `scripts/band-install push NAME FILE`: a name maps to one fixed path and size cap; no path ever comes from the request.
 */
object BandLibs {
    /** [testData]: a file used only by a benchmark, not a library other apps load. */
    class Lib(val id: String, val label: String, val purpose: String, val path: String, val maxBytes: Int, val testData: Boolean = false)

    const val KIB = 1024
    const val BUNDLE_DIR = "libs"
    const val BUNDLE_INDEX = "$BUNDLE_DIR/index.json"
    private val BUNDLE_FILE = Regex("[A-Za-z0-9_-][A-Za-z0-9_.-]{0,59}\\.f3lb")
    private val BUNDLE_SHA = Regex("[0-9a-f]{64}")

    data class Bundled(val id: String, val file: String, val size: Int, val sha256: String)
    enum class BundleState { MISSING, INSTALLED, UPDATE }

    fun parseBundledIndex(text: String?): Map<String, Bundled> {
        if (text == null) return emptyMap()
        return runCatching {
            val a = JSONObject(text).getJSONArray("libs")
            val out = LinkedHashMap<String, Bundled>()
            for (i in 0 until a.length()) {
                val o = a.getJSONObject(i)
                val id = o.getString("id")
                val lib = find(id) ?: continue
                val file = o.getString("file").also { require(BUNDLE_FILE.matches(it)) }
                val size = o.getInt("size").also { require(it in 1..lib.maxBytes) }
                val sha = o.getString("sha256").lowercase().also { require(BUNDLE_SHA.matches(it)) }
                out[id] = Bundled(id, file, size, sha)
            }
            out
        }.getOrDefault(emptyMap())
    }

    fun loadBundled(assets: android.content.res.AssetManager): Map<String, Bundled> =
        parseBundledIndex(runCatching { assets.open(BUNDLE_INDEX).use { it.readBytes().toString(Charsets.UTF_8) } }.getOrNull())

    fun readBundledBytes(assets: android.content.res.AssetManager, entry: Bundled): ByteArray {
        val lib = find(entry.id) ?: throw IllegalArgumentException("unknown library \"${entry.id}\"")
        val bytes = assets.open("$BUNDLE_DIR/${entry.file}").use { it.readNBytes(lib.maxBytes + 1) }
        check(entry.id, bytes)
        require(bytes.size == entry.size && BandInstall.sha256(bytes) == entry.sha256) { "${entry.file} does not match bundle index" }
        return bytes
    }

    fun bundleState(record: Record?, bundled: Bundled): BundleState = when {
        record == null -> BundleState.MISSING
        record.sha256 == bundled.sha256 && record.size == bundled.size -> BundleState.INSTALLED
        else -> BundleState.UPDATE
    }

    val CATALOG: List<Lib> = listOf(
        Lib("opuscodec", "Opus codec plugin", "Opus decoder and SBC encoder for the Music app (benchmark build)", "/user/opuscodec.f3x", 256 * KIB),
        Lib("opusclip", "Opus test clip", "Packed Opus clip the codec benchmark decodes", "/user/opusclip.f3oc", 256 * KIB, testData = true),
        Lib("musictest", "Music test track (slot 1)", "A hand-packed .f3sb for the first Music slot, to test the Opus engine before the companion can encode Opus; replaces whatever track sits in slot 1", "/user/music000.f3sb", 2 * 1024 * KIB, testData = true),
    )

    fun find(id: String?): Lib? = CATALOG.firstOrNull { it.id == id }

    /** The checks that need no band: a known id, a non-empty payload within the cap. Returns the lib. */
    fun check(id: String?, data: ByteArray?): Lib {
        val lib = find(id) ?: throw IllegalArgumentException("unknown library \"$id\" (known: ${CATALOG.joinToString { it.id }})")
        require(data != null && data.isNotEmpty()) { "missing data" }
        require(data.size <= lib.maxBytes) { "${lib.id} is ${data.size} bytes, over its limit of ${lib.maxBytes}" }
        return lib
    }

    /** Writes the file to the lib's fixed path, reads it back and compares every byte; returns the task text with the SHA-256. Blocking; throws on any failure. */
    fun push(files: BandFiles, id: String, data: ByteArray, progress: (Int) -> Unit = {}, onVerified: (Record) -> Unit = {}, now: () -> Long = System::currentTimeMillis): String {
        val lib = check(id, data)
        try { files.write(lib.path, data) { sent, total -> progress(if (total > 0) (sent.toLong() * 50 / total).toInt() else 0) } }
        catch (e: BandFiles.WriteNotStarted) { throw BandInstall.InstallException("the band did not accept the write (${e.message}); nothing was sent and ${lib.path} is untouched. Run the same command again.") }
        catch (e: java.io.IOException) { throw BandInstall.InstallException("transfer failed (${e.message}). " + BandInstall.afterFailedWrite(lib.path)) }
        val back = try { files.read(lib.path, lib.maxBytes) { done, total -> progress(50 + if (total > 0) (done.toLong() * 49 / total).toInt() else 0) } }
            catch (e: java.io.IOException) { throw BandInstall.InstallException("written but the read-back failed (${e.message}). " + BandInstall.afterFailedWrite(lib.path)) }
        if (back?.contentEquals(data) != true) throw BandInstall.InstallException("${lib.path} on the band differs from what was sent. " + BandInstall.afterFailedWrite(lib.path))
        val sha = BandInstall.sha256(data)
        onVerified(Record(lib.id, sha, data.size, now()))
        return "pushed ${lib.id} to ${lib.path}: ${data.size} bytes, read back identical, sha256 $sha"
    }

    /** The last verified push of one lib from this phone; not a reading of the band. */
    data class Record(val id: String, val sha256: String, val size: Int, val at: Long)

    /** Records kept per lib in SharedPreferences ([load]/[save] seams for tests). */
    class Store(private val load: () -> String?, private val save: (String) -> Unit) {
        @Synchronized fun all(): Map<String, Record> = runCatching {
            val o = JSONObject(load() ?: "{}")
            o.keys().asSequence().mapNotNull { id ->
                val r = o.getJSONObject(id)
                if (find(id) == null) null else id to Record(id, r.getString("sha256"), r.getInt("size"), r.getLong("at"))
            }.toMap()
        }.getOrDefault(emptyMap())
        /** Forgets the record of [id] (the band's file no longer matches it). */
        @Synchronized fun remove(id: String) {
            val left = all() - id
            val o = JSONObject()
            left.forEach { (k, v) -> o.put(k, JSONObject().put("sha256", v.sha256).put("size", v.size).put("at", v.at)) }
            save(o.toString())
        }
        @Synchronized fun put(r: Record) {
            if (find(r.id) == null) return
            val o = JSONObject()
            (all() + (r.id to r)).forEach { (id, v) -> o.put(id, JSONObject().put("sha256", v.sha256).put("size", v.size).put("at", v.at)) }
            save(o.toString())
        }
    }

    fun store(c: Context): Store {
        val p = c.applicationContext.getSharedPreferences("band-libs", Context.MODE_PRIVATE)
        return Store({ p.getString("records", null) }, { p.edit().putString("records", it).commit() })
    }
}
