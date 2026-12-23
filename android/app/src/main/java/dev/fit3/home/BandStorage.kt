package dev.fit3.home

/**
 * Read-only "Storage" check: the footprint of the files this project knows about on the band, read one by one through [BandFiles.read]
 * (`061<path>` + `062` blocks, the proven read path), plus the free-space measurement the Space probe band app saves in /user/space.txt ([BandSpace]).
 * The band's file service has no free-space command and the FI^ factory commands (FORMAT, RM) are never sent, so free space comes only from that file.
 * Firmware images (/user/ota/R390_WEB_FOTA.bin, sensorhub, tp, main app) and the band's own health and log data are not listed. Nothing is written.
 */
object BandStorage {
    enum class Group(val title: String) { SLOTS("Hub slots"), DATA("Data files"), PROBE("Probe and log files") }
    class Known(val path: String, val label: String, val group: Group, val max: Int, vararg val owners: String)
    enum class State { PRESENT, MISSING, OVER_LIMIT, TOMBSTONE }
    class Entry(val known: Known, val state: State, val size: Int, val detail: String? = null, val sha256: String? = null, val preview: String? = null)
    /** One installed band app: the slot, the app's name and the bytes it takes on the band. */
    class AppUse(val slot: Int, val name: String, val size: Int, val sha256: String?)
    /** [space]: the band's own free-space measurement ([BandSpace], saved by the Space probe), null when the band has none. */
    class Report(val entries: List<Entry>, val space: BandSpace.Measure? = null) {
        fun apps(): List<AppUse> = group(Group.SLOTS).withIndex().filter { it.value.state == State.PRESENT && it.value.detail != null }.map { (n, e) -> AppUse(n, e.detail!!, e.size, e.sha256) }
        fun group(g: Group) = entries.filter { it.known.group == g }
        fun subtotal(g: Group) = group(g).filter { it.state == State.PRESENT || it.state == State.TOMBSTONE }.sumOf { it.size.toLong() }
        val total get() = Group.values().sumOf { subtotal(it) }
        /** Null means no complete measurement: old reports and over-limit files are not zero. */
        fun appDataBytes(name: String): Long? {
            val paths = appDataPaths(name)
            val byPath = entries.associateBy { it.known.path }
            if (paths.any { byPath[it] == null || byPath[it]?.state == State.OVER_LIMIT }) return null
            return paths.sumOf { byPath[it]?.size?.toLong() ?: 0L }
        }
        fun appDataKnownBytes(name: String): Long = entries.filter { it.known.path in appDataPaths(name) && it.state == State.PRESENT }.sumOf { it.size.toLong() }
        fun render(): String = renderReport(this)
    }

    private const val KIB = 1024
    private const val SLOT_MAX = 64 * KIB            // BandInstall's read limit for a slot
    private const val SMALL = 16 * KIB            // generous: a file over its limit leaves the band export open (unverified), so limits sit well above the real caps
    private const val TEXT = 64 * KIB
    const val MAP_MAX = 512 * KIB                     // watch/mapfile.h MF_MAX_BYTES

    /** The hub slot paths come from [BandInstall.slotPath]; the others are written by the band apps or the companion (grep of the watch C sources and the Kotlin sources). */
    val FILES: List<Known> =
        (0 until BandInstall.SLOTS).map { Known(BandInstall.slotPath(it), "slot $it", Group.SLOTS, SLOT_MAX) } + listOf(
            Known(BandInstall.TILES_CFG, "tile config", Group.DATA, SMALL),
            Known(BandInstall.SHORTCUTS_CFG, "shortcuts grid", Group.DATA, SMALL, "Shortcuts"),
            Known(BandInstall.HUB_ORDER, "hub app order", Group.DATA, SMALL),
            Known(ReplyKeyboard.PATH, "reply keyboard selection", Group.DATA, SMALL),
            Known("/user/tilecap.bin", "tile capability response", Group.DATA, SMALL),
            Known(TodoFile.DAT_PATH, "to-do lists (phone to band)", Group.DATA, TodoFile.MAX_FILE, "To-do"),
            Known(TodoFile.SAV_PATH, "to-do marks (band to phone)", Group.DATA, TodoFile.MAX_FILE, "To-do"),
            Known(MusicIndex.PATH, "music metadata index", Group.DATA, MusicIndex.MAX_BYTES, "Music"),
            Known(MusicTransfer.REFRESH_PATH, "music library refresh hint", Group.DATA, MusicTransfer.REFRESH_BYTES, "Music"),
            Known(MusicPlaylists.PATH, "music playlists", Group.DATA, MusicPlaylists.MAX_BYTES, "Music"),
            Known(BandResult.PATH, "Home controls results", Group.DATA, SMALL, "Home controls"),
            Known(HomeLayoutModel.PATH, "Home controls layout", Group.DATA, SMALL, "Home controls"),
            Known("/user/level.sav", "level app save", Group.DATA, SMALL, "Level"),
            Known("/user/sets.sav", "sets timer save", Group.DATA, SMALL, "Sets timer"),
            Known("/user/counter.sav", "counter save", Group.DATA, SMALL, "Counter"),
            Known("/user/tenis.sav", "tennis match save", Group.DATA, SMALL, "Tennis Score"),
            Known("/user/mars.sav", "Mars production save", Group.DATA, SMALL, "Mars Production"),
            Known(MapSlots.maps[0], "map slot 1", Group.DATA, MAP_MAX, "Map"),
            Known(MapSlots.maps[1], "map slot 2", Group.DATA, MAP_MAX, "Map"),
            Known(MapSlots.maps[2], "map slot 3", Group.DATA, MAP_MAX, "Map"),
            Known(MapSlots.maps[3], "map slot 4", Group.DATA, MAP_MAX, "Map"),
            Known(MapSlots.refs[0], "map slot 1 pins", Group.DATA, SMALL, "Map"),
            Known(MapSlots.refs[1], "map slot 2 pins", Group.DATA, SMALL, "Map"),
            Known(MapSlots.refs[2], "map slot 3 pins", Group.DATA, SMALL, "Map"),
            Known(MapSlots.refs[3], "map slot 4 pins", Group.DATA, SMALL, "Map"),
            Known(MapSlots.PATH, "map slot index", Group.DATA, SMALL, "Map"),
            Known(MapSlots.ACTIVE_PATH, "active map slot", Group.DATA, SMALL, "Map"),
            Known(MapSlots.GUARD_PATH, "map storage guard", Group.DATA, SMALL, "Map"),
            Known("${MapSlots.DIR}/mapcfg.bin", "map settings", Group.DATA, SMALL, "Map"),
            Known("${MapSlots.DIR}/mapgps.bin", "map GPS", Group.DATA, SMALL, "Map"),
            Known("${MapSlots.DIR}/mappos.bin", "map position", Group.DATA, SMALL, "Map"),
            Known("${MapSlots.DIR}/mapview.bin", "map view", Group.DATA, SMALL, "Map"),
            Known("${MapSlots.DIR}/mapstep.bin", "map step checkpoint", Group.DATA, SMALL, "Map"),
            Known(dev.fit3.home.map.RouteOverlay.PATH, "map route overlay", Group.DATA, SMALL, "Map"),
            Known(dev.fit3.home.map.RouteStatus.PATH, "map route status", Group.DATA, SMALL, "Map"),
            *(0 until PhotoFrame.SLOTS).map { Known(PhotoFrame.path(it), "photo slot $it (phone to band)", Group.DATA, PhotoFrame.MAX_BYTES + KIB, "Photo") }.toTypedArray(),
            Known(PhotoFrame.STATUS_PATH, "photo request status", Group.DATA, SMALL, "Photo"),
            Known("/user/mapapp.txt", "map app note", Group.PROBE, TEXT, "Map"),
            Known("/user/mapprobe.txt", "map probe", Group.PROBE, TEXT, "Map probe"),
            Known("/user/mapprobe.pos", "map probe positions", Group.PROBE, TEXT, "Map probe"),
            Known("/user/ticktest.txt", "tick test", Group.PROBE, TEXT, "Tick test", "Tick fault"),
            Known("/user/flagarm.txt", "flag arm", Group.PROBE, TEXT, "Flag arm test"),
            Known("/user/flagprobe.txt", "flag probe", Group.PROBE, TEXT, "Flag probe"),
            Known("/user/gpspinchk.txt", "GPS pin check", Group.PROBE, TEXT, "GPS pin check"),
            Known("/user/gpspin.txt", "GPS pin", Group.PROBE, TEXT, "GPS pin test"),
            Known("/user/applist.txt", "app list dump", Group.PROBE, TEXT, "ListProbe"),
            Known("/user/noticedump.txt", "notice dump", Group.PROBE, TEXT, "Notice dump"),
            Known("/user/probe.seq", "probe sequence", Group.PROBE, TEXT, "Notice probe"),
            Known("/user/probe.txt", "probe", Group.PROBE, TEXT, "Sensor probe"),
            Known("/user/probe.tmp", "probe temp", Group.PROBE, TEXT),
            Known("/user/gesture.bin", "gesture recordings", Group.PROBE, 192 * KIB, "Gesture probe"),   // watch/gesturelog.h GlFile
            Known(BandSpace.PATH, "Storage manager result", Group.PROBE, BandSpace.MAX, "Storage manager"),
            Known("${MusicTransfer.DIR}/log.txt", "Music diagnostic log", Group.PROBE, 2 * KIB, "Music"),
            Known("/user/opusbench.txt", "Opus benchmark result", Group.PROBE, 4 * KIB),
        ) + BandLibs.CATALOG.map { Known(it.path, it.label, Group.PROBE, it.maxBytes) }

    /** Ownership and limits live beside each fixed file, including files shared by multiple apps. */
    fun appDataPaths(name: String): Set<String> = FILES.filter { name in it.owners }.mapTo(linkedSetOf()) { it.path }

    private fun overLimit(e: BandFiles.BandException) = e.message?.contains("over the limit") == true

    /** Keep small previews, never whole maps or other potentially large data in preferences. */
    private fun preview(path: String, bytes: ByteArray): String {
        if (path.endsWith(".txt")) {
            val n = minOf(bytes.size, 2048)
            val text = String(bytes, 0, n, Charsets.UTF_8).map { if (it == '\n' || it == '\r' || it == '\t' || !it.isISOControl()) it else '�' }.joinToString("")
            return if (n < bytes.size) "$text\n…" else text
        }
        val n = minOf(bytes.size, 32)
        return bytes.take(n).joinToString(" ") { "%02x".format(it.toInt() and 255) } + if (n < bytes.size) " …" else ""
    }

    /**
     * Reads every known file with [read] (path, limit) -> bytes or null for no file, pausing [pause] ms after each file that exists. A file over its limit is reported,
     * not fatal; any other failure (a dead link, a bad block) propagates, since the later reads would fail the same way.
     */
    fun check(read: (String, Int) -> ByteArray?, pause: (Long) -> Unit = { Thread.sleep(it) }, progress: (done: Int, total: Int) -> Unit = { _, _ -> }, paths: Set<String>? = null): Report {
        var space: ByteArray? = null
        val selected = FILES.filter { paths == null || it.path in paths }
        val entries = selected.mapIndexed { i, k ->
            val e = try {
                val d = read(k.path, k.max)
                if (k.path == BandSpace.PATH) space = d
                when {
                    d == null -> Entry(k, State.MISSING, 0)
                    k.group == Group.SLOTS -> runCatching { F3x.parse(d).name }.fold({ Entry(k, State.PRESENT, d.size, it, BandInstall.sha256(d)) }, { Entry(k, State.TOMBSTONE, d.size, "not an app") })
                    else -> Entry(k, State.PRESENT, d.size, preview = if (paths != null) preview(k.path, d) else null)
                }
            } catch (x: BandFiles.BandException) { if (overLimit(x)) Entry(k, State.OVER_LIMIT, 0) else throw x }
            if (e.state != State.MISSING) pause(250)     // a missing file's answer is already followed by a 300 ms quiet wait in BandFiles.read
            progress(i + 1, selected.size); e
        }
        return Report(entries, BandSpace.parse(space))
    }

    /** The report as JSON text (the last check is kept on the phone so the section shows it before the next band session). */
    fun toJson(r: Report): String = org.json.JSONObject().put("space", r.space?.let { m ->
        org.json.JSONObject().put("part", m.part).put("user", m.user?.let { listOf(it.free, it.total) }?.let(::JSONArrayOf)).put("nand", m.nand?.let { listOf(it.free, it.total) }?.let(::JSONArrayOf))
    }).put("files", org.json.JSONArray().also { a ->
        r.entries.forEach { e -> a.put(org.json.JSONObject().put("p", e.known.path).put("s", e.state.name).put("z", e.size).put("d", e.detail).put("h", e.sha256).put("v", e.preview)) }
    }).toString()

    private fun JSONArrayOf(l: List<Long>) = org.json.JSONArray().also { a -> l.forEach { a.put(it) } }

    /** The report in [text] as written by [toJson]; null when it is not one. Files this build does not know are dropped. */
    fun fromJson(text: String?): Report? = runCatching {
        val o = org.json.JSONObject(text ?: return null)
        val byPath = FILES.associateBy { it.path }
        val entries = o.getJSONArray("files").let { a -> (0 until a.length()).mapNotNull { i ->
            val j = a.getJSONObject(i); val k = byPath[j.getString("p")] ?: return@mapNotNull null
            Entry(k, State.valueOf(j.getString("s")), j.getInt("z").also { require(it >= 0) }, j.optString("d", "").ifEmpty { null }, j.optString("h", "").ifEmpty { null }, j.optString("v", "").ifEmpty { null }?.take(4096))
        } }
        fun dev(a: org.json.JSONArray?) = a?.let { BandSpace.Device(it.getLong(0), it.getLong(1)) }
        val space = o.optJSONObject("space")?.let { BandSpace.Measure(it.getInt("part"), dev(it.optJSONArray("user")), dev(it.optJSONArray("nand"))) }
        if (entries.isEmpty()) null else Report(entries, space)
    }.getOrNull()

    fun check(files: BandFiles, pause: (Long) -> Unit = { Thread.sleep(it) }, progress: (Int, Int) -> Unit = { _, _ -> }): Report = check({ p, l -> files.read(p, l) }, pause, progress)

    private fun line(e: Entry): String {
        val k = e.known
        val what = when (e.state) {
            State.MISSING -> "-"
            State.OVER_LIMIT -> "over limit"
            else -> "${e.size} bytes"
        }
        val tag = if (k.group == Group.SLOTS) (e.detail?.let { "  ($it)" } ?: "") else "  (${k.label})"
        return "${k.path}  $what  (max ${k.max})$tag"
    }

    fun renderReport(r: Report): String = buildString {
        for (g in Group.values()) {
            append(g.title).append('\n')
            r.group(g).forEach { append("  ").append(line(it)).append('\n') }
            append("  subtotal: ").append(r.subtotal(g)).append(" bytes\n")
        }
        append("Total read: ").append(r.total).append(" bytes\n")
        r.entries.filter { it.state == State.OVER_LIMIT }.takeIf { it.isNotEmpty() }?.let {
            append("Over limit (not counted): ").append(it.joinToString { e -> e.known.path }).append('\n')
        }
        r.space?.let { m ->
            append("Free space (the band's background figures, kept up to date while its Music player is resident and idle, or from the last Space probe opening; the firmware's own estimate): ")
            listOfNotNull(m.user?.let { "/user ${BandSpace.size(it.free)} free of ${BandSpace.size(it.total)}" }, m.nand?.let { "/nand ${BandSpace.size(it.free)} free of ${BandSpace.size(it.total)}" }).joinTo(this, "; ")
            append('\n')
        } ?: append("Free space: not measured yet (the band's background job writes it after Music has been opened once since the band started and has been idle for a minute; then check again).\n")
        append("Notes: ")
        append("Not included: the firmware images (/user/ota/R390_WEB_FOTA.bin about 18.3 MB, sensorhub, tp, main app) and the band's own health and log data. ")
        append("Read only: nothing was written.")
    }
}
