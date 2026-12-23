package dev.fit3.home

import org.json.JSONObject

/**
 * The band apps bundled into the APK (assets/f3x, written by scripts/bundle-f3x) and what the band holds, as pure logic.
 * index.json: {"apps": [{"file", "name", "size", "sha256", "kind": "app" | "test", "bundled"?: false, "keyboard"?: true}]}; "bundled": false (absent = true) lists an app whose .f3x is not in the APK (the optional test apps: installed from the PC, docs/install.md);
 * "keyboard": true (absent = false) marks an app that implements the reply keyboard ABI ([ReplyKeyboard], scripts/bundle_f3x.py KEYBOARD_APPS). Installing goes through [BandInstall.install] (same-name slot, else first free).
 */
object BandApps {
    const val ASSET_DIR = "f3x"
    const val INDEX_ASSET = "$ASSET_DIR/index.json"

    enum class Kind { APP, TEST }
    /** [version] is the bundled build's version ("1.3", from watch/app-versions.json via the index), "" for an index without versions. */
    data class Entry(val file: String, val name: String, val size: Int, val sha256: String, val kind: Kind, val version: String = "",
                      /** false: the catalog lists the app but its bytes are not in the APK assets; only a private update ([BandAppUpdates]) can supply them. */
                      val bundled: Boolean = true,
                      /** A discovered app has no installable catalog bytes; its identity is its band slot. */
                      val discoveredSlot: Int? = null, val customLabel: String? = null,
                      /** The app is a reply keyboard: the "Reply keyboard" choice lists it first ([ReplyKeyboard.choices]). */
                      val keyboard: Boolean = false) {
        val displayName: String get() = customLabel ?: name
    }
    enum class Problem { MISSING, MALFORMED }
    /** [problem] is null when the index is usable; entries are empty otherwise. */
    data class Index(val entries: List<Entry>, val problem: Problem? = null, val history: Map<String, Map<String, String>> = emptyMap()) {
        /** The version of the build with [sha256] of the app called [name] (any build the bundle ever held), null when this companion does not know those bytes. */
        fun versionOf(name: String, sha256: String?): String? = sha256?.let { history[name]?.get(it) }
        /** The version of what [slot] holds: the history of its bytes first, else the version stamped in its header (an app built elsewhere), else null. */
        fun versionOf(name: String, slot: BandInstall.Slot?): String? = versionOf(name, slot?.sha256) ?: slot?.version
    }

    private val FILE = Regex("[A-Za-z0-9_-][A-Za-z0-9_.-]{0,59}\\.f3x")
    private val SHA = Regex("[0-9a-f]{64}")

    /** [text] null = no index asset. Anything that is not a usable index (bad JSON, no usable entry, a bad or duplicate entry) gives no entries and a problem. */
    fun parseIndex(text: String?): Index {
        if (text == null) return Index(emptyList(), Problem.MISSING)
        return try {
            val a = JSONObject(text).getJSONArray("apps")
            val entries = (0 until a.length()).map { i ->
                val o = a.getJSONObject(i)
                val kind = when (o.getString("kind")) { "app" -> Kind.APP; "test" -> Kind.TEST; else -> error("kind") }
                Entry(o.getString("file").also { require(FILE.matches(it)) }, o.getString("name").also { require(it.isNotEmpty()) },
                    o.getInt("size").also { require(it > 0) }, o.getString("sha256").lowercase().also { require(SHA.matches(it)) }, kind, o.optString("version", ""), o.optBoolean("bundled", true),
                    keyboard = o.optBoolean("keyboard", false))
            }
            if (entries.isEmpty() || entries.map { it.file }.toSet().size != entries.size || entries.map { it.name }.toSet().size != entries.size) Index(emptyList(), Problem.MALFORMED)
            else Index(entries, null, parseHistory(JSONObject(text).optJSONObject("history")))
        } catch (_: Exception) { Index(emptyList(), Problem.MALFORMED) }
    }

    private fun parseHistory(h: JSONObject?): Map<String, Map<String, String>> = h?.keys()?.asSequence()?.associateWith { name ->
        h.getJSONObject(name).let { b -> b.keys().asSequence().filter { SHA.matches(it) }.associateWith { b.getString(it) } }
    } ?: emptyMap()

    /** The bundled index read from the APK assets. */
    fun load(assets: android.content.res.AssetManager): Index =
        parseIndex(runCatching { assets.open(INDEX_ASSET).use { it.readBytes().toString(Charsets.UTF_8) } }.getOrNull())

    fun apps(i: Index) = i.entries.filter { it.kind == Kind.APP }
    fun tests(i: Index) = i.entries.filter { it.kind == Kind.TEST }

    /** Include installed apps that have no catalog entry, without claiming the companion has their bytes. */
    fun visibleEntries(index: Index, table: List<BandInstall.Slot?>?): List<Entry> {
        val names = index.entries.map { it.name }.toSet()
        val represented = mutableSetOf<String>()
        val extra = table.orEmpty().mapIndexedNotNull { slot, app ->
            val name = app?.name ?: return@mapIndexedNotNull null
            if (name in names && represented.add(name)) null else Entry("", name, app.size, app.sha256 ?: "", Kind.APP, bundled = false, discoveredSlot = slot)
        }
        return index.entries + extra
    }

    /** [entries] in the user's [saved] name order; names it does not know follow in index order, saved names no longer bundled are dropped. */
    fun ordered(entries: List<Entry>, saved: List<String>): List<Entry> {
        val remaining = entries.toMutableList()
        val first = saved.mapNotNull { name -> remaining.indexOfFirst { it.name == name }.takeIf { it >= 0 }?.let { remaining.removeAt(it) } }
        return first + remaining
    }

    /** Moves [from] to where [to] is (the others shift); unknown names change nothing. */
    fun move(order: List<String>, from: String, to: String): List<String> {
        val a = order.indexOf(from); val b = order.indexOf(to)
        if (a < 0 || b < 0 || a == b) return order
        return order.toMutableList().apply { removeAt(a); add(b, from) }
    }

    /** [full] with the places of the names in [group] refilled with [newGroup] (same names, new sequence); the others keep their places. */
    fun reorderGroup(full: List<String>, group: List<String>, newGroup: List<String>): List<String> {
        val set = group.toSet(); val next = newGroup.iterator()
        return full.map { if (it in set && next.hasNext()) next.next() else it }
    }

    /** The names of the installed apps in the band's own order ([slots] from hub.ord, null = no file: slot order); installed apps it does not list follow by slot. */
    fun orderFromBand(table: List<BandInstall.Slot?>, slots: List<Int>?): List<String> {
        val listed = (slots ?: emptyList()).filter { table.getOrNull(it)?.name != null }
        return (listed + table.indices.filter { table[it]?.name != null && it !in listed }).map { table[it]!!.name!! }
    }

    /** The slots for hub.ord: the apps in [order], then any other installed slot (not in the catalog) by slot number. */
    fun hubSlots(index: Index, order: List<String>, table: List<BandInstall.Slot?>): List<Int> {
        val all = ordered(visibleEntries(index, table), order)
        val named = all.mapNotNull { e -> e.discoveredSlot ?: table.indexOfFirst { it?.name == e.name }.takeIf { it >= 0 } }
        return (named + table.indices.filter { table[it]?.name != null && it !in named }).distinct().take(BandInstall.HUB_ORDER_MAX)
    }

    /**
     * The last build of each app that sent its commands through the old Fit 3 Link notification reply; later builds send BLE
     * reserved-seq frames ([BleListenService]). These are the builds of the public v0.3 release, the last one before the BLE transport landed.
     */
    val LEGACY_LINK_MAX = mapOf("Home controls" to "1.6", "Map" to "1.47", "Photo" to "1.10", "WhatsApp viewer" to "1.14")

    /** Numeric dotted comparison ("1.10" > "1.9"); null when either side is not a dotted number. */
    fun compareVersions(a: String, b: String): Int? {
        val x = a.split('.').map { it.toIntOrNull() ?: return null }
        val y = b.split('.').map { it.toIntOrNull() ?: return null }
        for (i in 0 until maxOf(x.size, y.size)) { val c = (x.getOrElse(i) { 0 }).compareTo(y.getOrElse(i) { 0 }); if (c != 0) return c }
        return 0
    }

    /** True when the installed build of [name] is a known build at or below [LEGACY_LINK_MAX]: it needs the Fit 3 Link notification. Unknown builds are not flagged. */
    fun needsLinkUpdate(name: String, installedVersion: String?): Boolean {
        val max = LEGACY_LINK_MAX[name] ?: return false
        return (compareVersions(installedVersion ?: return false, max) ?: return false) <= 0
    }

    /**
     * NOT_READ: the band was not read yet. CURRENT: a slot holds this build: these exact bytes, or the same build without (or with another copy of)
     * the header version stamp. DIFFERENT: a slot holds an app of this name and another build (an install updates it).
     */
    enum class State { NOT_READ, NOT_INSTALLED, CURRENT, DIFFERENT }
    data class Status(val state: State, val slot: Int? = null)

    /**
     * [table] is the last read of the 16 slots, or null before the first read. The first slot with the app's name decides. [history] is the index
     * history of [e]'s name (hash to version): the registry gives each content one version, so a slot whose hash the history maps to [e]'s version
     * is the same build, e.g. installed before the version was stamped into the header.
     */
    fun status(e: Entry, table: List<BandInstall.Slot?>?, history: Map<String, String> = emptyMap()): Status {
        if (table == null) return Status(State.NOT_READ)
        e.discoveredSlot?.let { slot ->
            return if (table.getOrNull(slot)?.name == e.name) Status(State.CURRENT, slot) else Status(State.NOT_INSTALLED)
        }
        val slot = table.indexOfFirst { it?.name == e.name }
        if (slot < 0) return Status(State.NOT_INSTALLED)
        val sha = table[slot]!!.sha256
        val same = sha == e.sha256 || (e.customLabel == null && e.version.isNotEmpty() && sha != null && history[sha] == e.version)
        return Status(if (same) State.CURRENT else State.DIFFERENT, slot)
    }

    /** The file's bytes, checked against the index (size, hash) and the .f3x rules, and that the header carries the indexed name. */
    fun verified(e: Entry, data: ByteArray): ByteArray {
        if (data.size != e.size || BandInstall.sha256(data) != e.sha256) throw BandInstall.InstallException("${e.file} in the app does not match its index entry")
        val app = try { F3x.parse(data) } catch (x: F3x.F3xException) { throw BandInstall.InstallException("${e.file} is not a valid .f3x: ${x.message}") }
        if (app.name != e.name) throw BandInstall.InstallException("${e.file} holds \"${app.name}\", the index says \"${e.name}\"")
        return data
    }

    /**
     * What an install changed: the new table and the install result. [fresh]: every slot of [table] was read in this session; false when only the
     * slot that changed was (the rest comes from the caller's earlier reading), so the caller keeps that reading's timestamp.
     */
    data class Outcome(val installed: BandInstall.Installed?, val table: List<BandInstall.Slot?>, val read: Boolean = false, val hubSlots: List<Int>? = null, val fresh: Boolean = true,
                       /** The slot this session read was not as the caller's cached table said ([BandInstall.Installed.hintMismatch]): the cached table is in doubt. */
                       val desync: Boolean = false)

    /**
     * One session's work: install [data] (slot null = same name, else first free; [force] with a slot overwrites another app), then the table.
     * [reread] (default): read all 16 slots again afterwards. With [reread] false the table is the one the install already holds: the full scan it
     * made to choose the slot (fresh, and the slot just written is verified byte for byte), or [hint] with the written slot replaced ([Outcome.fresh]
     * false). An install that has no table at all still reads the 16 slots. [hint] also lets an update of an app whose slot it knows read only that slot first.
     */
    fun installAndList(files: BandFiles, data: ByteArray, slot: Int?, force: Boolean, pause: (Long) -> Unit = { Thread.sleep(it) },
                       hint: List<BandInstall.Slot?>? = null, reread: Boolean = true, progress: (InstallProgress.Step) -> Unit = {}): Outcome {
        val done = BandInstall.install(files, data, slot, force, pause, hint, progress)
        val known = done.table
        if (!reread && known != null) return Outcome(done, known, fresh = done.scanned, desync = done.hintMismatch)
        return Outcome(done, BandInstall.list(files, pause) { progress(InstallProgress.Step(InstallProgress.Phase.REREAD, it, BandInstall.SLOTS)) })
    }

    /** Removes [slot] (the 8-byte marker, read back). With [hint] (a table read earlier) the answer is that table with the slot replaced by what was verified, [Outcome.fresh] false; without it all 16 slots are read. */
    fun removeAndList(files: BandFiles, slot: Int, pause: (Long) -> Unit = { Thread.sleep(it) }, hint: List<BandInstall.Slot?>? = null): Outcome {
        val old = BandInstall.remove(files, slot)
        if (hint != null && hint.size == BandInstall.SLOTS)
            return Outcome(null, hint.toMutableList().also { it[slot] = BandInstall.Slot(null, BandInstall.TOMBSTONE.size, BandInstall.sha256(BandInstall.TOMBSTONE)) }, fresh = false, desync = hint[slot] != old)
        return Outcome(null, BandInstall.list(files, pause))
    }
}
