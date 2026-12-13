package dev.fit3.home

import android.content.Context
import android.content.res.AssetManager
import java.io.File
import java.util.Base64
import org.json.JSONObject

/** ADB-provisioned files live under filesDir, outside the APK and inaccessible to other apps.
 * Each <catalog filename>.json is a complete, atomically replaced envelope. Never trust its contents. */
object BandAppUpdates {
    const val DIR = "band-app-updates"
    const val MAX_ENVELOPE = 128 * 1024
    const val MAX_APP = 64 * 1024
    private val publicationLock = Any()
    fun <T> serialized(work: () -> T): T = synchronized(publicationLock) { work() }

    data class Update(val entry: BandApps.Entry, val bytes: ByteArray)
    data class Snapshot(val index: BandApps.Index, internal val updates: Map<String, Update>, internal val invalid: Set<String>) {
        /** Snapshot bytes and metadata always belong together. A broken override never silently installs an older APK copy. */
        fun privateBytes(file: String, sha256: String): ByteArray {
            if (file in invalid) throw BandInstall.InstallException("Invalid private update for $file")
            val update = updates[file] ?: throw BandInstall.InstallException("No valid private update for $file")
            if (update.entry.sha256 != sha256) throw BandInstall.InstallException("Private update changed; retry")
            return update.bytes.copyOf()
        }
        /** Generic installs of known apps must match the catalog the companion currently displays. */
        fun checkGenericInstall(data: ByteArray) {
            if (index.problem != null) throw BandInstall.InstallException("App catalog unavailable; cannot validate install")
            val name = F3x.parse(data).name
            val entry = index.entries.firstOrNull { it.name == name } ?: return
            if (entry.file in invalid) throw BandInstall.InstallException("Invalid private update for $name; replace or remove it")
            BandApps.verified(entry, data)
        }
        /** Whether [bytes] can supply this entry: it is bundled in the APK, or a valid private update holds its bytes. */
        fun hasBytes(e: BandApps.Entry) = e.file !in invalid && (e.bundled || e.file in updates)
        fun bytes(e: BandApps.Entry, assets: AssetManager): ByteArray = bytes(e) { assets.open(it) }
        fun bytes(e: BandApps.Entry, open: (String) -> java.io.InputStream): ByteArray {
            if (e.file in invalid) throw BandInstall.InstallException("Invalid private update for ${e.name}; replace or remove it")
            if (index.entries.none { it == e }) throw BandInstall.InstallException("App catalog changed; reopen Band apps")
            if (!hasBytes(e)) throw BandInstall.InstallException("${e.name} is not bundled in this companion; install it from the PC with scripts/update-band-app and scripts/band-install install-private")
            val data = updates[e.file]?.bytes ?: open("${BandApps.ASSET_DIR}/${e.file}").use { it.readBytes() }
            return BandApps.verified(e, data)
        }
    }

    /** Parse only updates to known catalog entries; validate the entire binary before accepting metadata. */
    fun decode(base: BandApps.Entry, text: String): Update? = try {
        val o = JSONObject(text)
        require(o.getString("base_sha256") == base.sha256)
        val e = BandApps.Entry(o.getString("file"), o.getString("name"), o.getInt("size"), o.getString("sha256"),
            when (o.getString("kind")) { "app" -> BandApps.Kind.APP; "test" -> BandApps.Kind.TEST; else -> error("kind") }, o.getString("version"), base.bundled)
        require(e.file == base.file && e.name == base.name && e.kind == base.kind)
        require(e.size in 1..MAX_APP && e.sha256.matches(Regex("[0-9a-f]{64}")) && e.version.length <= 64)
        val data = Base64.getDecoder().decode(o.getString("data"))
        BandApps.verified(e, data)
        Update(e, data)
    } catch (_: Exception) { null }

    private fun boundedText(file: File): String {
        require(file.isFile && file.length() in 1..MAX_ENVELOPE.toLong())
        return file.inputStream().use { input ->
            val data = ByteArray(MAX_ENVELOPE + 1); var n = 0
            while (n < data.size) { val read = input.read(data, n, data.size - n); if (read <= 0) break; n += read }
            require(n in 1..MAX_ENVELOPE)
            String(data, 0, n, Charsets.UTF_8)
        }
    }

    /** The staging file is untrusted. Publish a verified copy, never rename the externally writable staging file. */
    fun publish(base: BandApps.Index, directory: File, filename: String, sha256: String) = serialized {
        val entry = base.entries.singleOrNull { it.file == filename }
            ?: throw BandInstall.InstallException("Unknown private app $filename")
        require(sha256.matches(Regex("[0-9a-f]{64}")))
        val staged = File(directory, ".pending-$sha256.json")
        val text = boundedText(staged)
        val update = decode(entry, text) ?: throw BandInstall.InstallException("Invalid private update for $filename")
        if (update.entry.sha256 != sha256) throw BandInstall.InstallException("Private update hash mismatch")
        val tmp = File.createTempFile(".publish-", ".tmp", directory)
        try {
            tmp.outputStream().use { it.write(text.toByteArray(Charsets.UTF_8)); it.fd.sync() }
            if (!tmp.renameTo(File(directory, "$filename.json"))) throw BandInstall.InstallException("Could not publish private update")
        } finally { tmp.delete() }
    }

    fun snapshot(base: BandApps.Index, directory: File): Snapshot {
        if (base.problem != null) return Snapshot(base, emptyMap(), emptySet())
        val updates = mutableMapOf<String, Update>(); val invalid = mutableSetOf<String>()
        for (entry in base.entries) {
            val file = File(directory, entry.file + ".json")
            if (!file.exists()) continue
            val text = runCatching { boundedText(file) }.getOrNull()
            val baseHash = text?.let { runCatching { JSONObject(it).getString("base_sha256") }.getOrNull() }
            if (baseHash != null && baseHash.matches(Regex("[0-9a-f]{64}")) && baseHash != entry.sha256) continue
            val update = text?.let { decode(entry, it) }
            if (update == null) invalid.add(entry.file) else updates[entry.file] = update
        }
        val entries = base.entries.map { updates[it.file]?.entry ?: it }
        val history = base.history.mapValues { it.value.toMutableMap() }.toMutableMap()
        for (update in updates.values) if (update.entry.version.isNotEmpty())
            history.getOrPut(update.entry.name) { mutableMapOf() }[update.entry.sha256] = update.entry.version
        return Snapshot(BandApps.Index(entries, history = history), updates, invalid)
    }

    /** Custom files are keyed by the embedded band identity, and always validated again when loaded. */
    fun load(ctx: Context): Snapshot = serialized {
        val base = snapshot(BandApps.load(ctx.assets), File(ctx.filesDir, DIR))
        val extra = CustomBandApps.load(File(ctx.filesDir, CustomBandApps.DIR), base.index)
        val history = base.index.history.mapValues { it.value.toMutableMap() }.toMutableMap()
        extra.forEach { history.getOrPut(it.entry.name) { mutableMapOf() }[it.entry.sha256] = it.entry.version }
        Snapshot(base.index.copy(entries = base.index.entries + extra.map { it.entry }, history = history),
            base.updates + extra.associateBy { it.entry.file }, base.invalid)
    }
}
