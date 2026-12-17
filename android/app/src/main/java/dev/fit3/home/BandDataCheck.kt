package dev.fit3.home

import java.io.IOException

/**
 * "Check band data": reads the real files behind every copy the phone keeps (the hub table, the tile and shortcut settings, the music listing, the map slot names,
 * the watch face picture, the library push records) with no trust in those copies, compares, and REPLACES each copy with what the band holds.
 * Read only: nothing here writes to the band. A section that cannot be read is reported and its copy is left alone.
 * The phone side is behind [Caches] and the band behind a session function, so the logic runs in host tests with a fake band.
 * The rules for where this is needed: docs/band-data-paths.md ("Phone-side copies and desync").
 */
class BandDataCheck(private val caches: Caches, private val between: (BandFiles?) -> Unit = {}) {
    /** Thrown by [between] to stop the check at the next file boundary (the user's Cancel). */
    class Cancelled : RuntimeException("cancelled")

    /** The phone-side copies, one pair of functions per section. [save] functions replace the copy with the band's truth (and time-stamp it). */
    interface Caches {
        fun apps(): List<BandInstall.Slot?>?
        /** The installed apps' names in the order the Band apps screen shows them, and whether the user changed it without saving it to the band. */
        fun appOrder(): List<String>?
        fun appOrderDirty(): Boolean
        fun saveApps(table: List<BandInstall.Slot?>, order: List<String>?)
        fun tiles(): List<Int>?
        fun tilesDirty(): Boolean
        fun saveTiles(selection: List<Int>)
        fun shortcuts(): List<Int>?
        fun shortcutsDirty(): Boolean
        fun saveShortcuts(cells: List<Int>)
        fun music(): MusicBandCache.Snapshot?
        fun saveMusic(slots: List<MusicBand.Slot>)
        /** What the Music screen holds in memory about playlists is dropped; nothing is stored. */
        fun playlistsRead(lists: List<MusicPlaylists.ListEntry>?)
        fun mapNames(): List<String?>?
        fun saveMapNames(names: List<String?>)
        fun faceId(): Int?
        /** Reads the face list and the preview file again and replaces the stored picture; returns the band's current face id. */
        fun refreshFace(files: BandFiles): Int
        fun libRecords(): Map<String, BandLibs.Record>
        fun dropLib(id: String)
    }

    enum class Verdict { OK, FIXED, ATTENTION, FAILED, SKIPPED }

    /** [differences]: how many items of the copy were wrong. [busy]: the section failed only because the band link was held by someone else. */
    data class Report(val section: BandSection, val verdict: Verdict, val detail: String, val differences: Int = 0, val busy: Boolean = false) {
        fun line() = "${section.title}: $detail"
    }

    /** [interrupted]: why not every selected section ran (null when all did). */
    data class Result(val reports: List<Report>, val interrupted: String? = null)

    private val weights = mapOf(BandSection.APPS to 25, BandSection.TILES to 3, BandSection.SHORTCUTS to 3, BandSection.MUSIC to 40, BandSection.PLAYLISTS to 4,
        BandSection.MAPS to 3, BandSection.FACE to 10, BandSection.LIBS to 12)

    /**
     * Checks [sections] (the music songs first; every other section in one session). [band] runs a block on one connected session. [music] supplies the
     * band's songs (the app: the band's fresh index scan, [MusicIndexFetch]); null reads every slot header itself in as many sessions as [MusicBand.list]
     * asks for. [progress] gets the overall percent and a short text. Never throws for a band problem: it is in the report.
     */
    fun run(sections: Collection<BandSection>, band: (work: (BandFiles) -> Unit) -> Unit, progress: (percent: Int, text: String) -> Unit = { _, _ -> },
            pause: (Long) -> Unit = { Thread.sleep(it) }, music: (() -> List<MusicBand.Slot>)? = null): Result {
        val wanted = BandSection.values().filter { it in sections }
        val total = wanted.sumOf { weights.getValue(it) }.coerceAtLeast(1)
        val start = HashMap<BandSection, Int>()
        var acc = 0
        wanted.forEach { start[it] = acc * 100 / total; acc += weights.getValue(it) }
        fun span(s: BandSection) = start.getValue(s) to ((start.getValue(s) + weights.getValue(s) * 100 / total).coerceAtMost(100))
        fun range(s: BandSection, text: String): (Int, Int) -> Unit = { done, count ->
            val (from, to) = span(s)
            if (count > 0) progress(from + ((to - from).toLong() * done.coerceIn(0, count) / count).toInt(), text)
        }

        val reports = LinkedHashMap<BandSection, Report>()
        var interrupted: String? = null
        // Files read in this run that later sections compare against (the playlists need the songs as they are now).
        var freshSongs: List<MusicBand.Slot>? = null

        fun guarded(s: BandSection, work: () -> Report) {
            between(null)
            progress(span(s).first, "Checking ${s.title.lowercase()}…")
            reports[s] = try { work() } catch (e: IOException) {
                Report(s, Verdict.FAILED, "could not read the band (${e.message ?: e.javaClass.simpleName}); the phone's copy was left as it was", busy = e is LinkException && e.kind == SyncError.BAND_BUSY)
            } catch (e: IllegalArgumentException) {
                Report(s, Verdict.FAILED, "the band's data is not valid (${e.message}); the phone's copy was left as it was")
            }
            progress(span(s).second, "${s.title} done")
        }

        try {
            if (BandSection.MUSIC in wanted) guarded(BandSection.MUSIC) {
                val onSlot = range(BandSection.MUSIC, "Checking music songs…")
                val list = music?.let { between(null); it() } ?: MusicBand.list(band, pause) { n -> between(null); onSlot(n, MusicTransfer.SLOTS) }
                freshSongs = list
                checkMusic(list)
            }
            val rest = wanted.filter { it != BandSection.MUSIC }
            if (rest.isNotEmpty()) {
                try {
                    band { files ->
                        for (s in rest) {
                            between(files)
                            guarded(s) { checkOne(s, files, range(s, "Checking ${s.title.lowercase()}…"), freshSongs, pause) }
                        }
                    }
                } catch (e: IOException) {
                    // The session itself failed (connect, link held): every section that did not run is reported with the reason.
                    rest.filter { it !in reports }.forEach { s ->
                        reports[s] = Report(s, Verdict.FAILED, "could not read the band (${e.message ?: e.javaClass.simpleName}); the phone's copy was left as it was",
                            busy = e is LinkException && e.kind == SyncError.BAND_BUSY)
                    }
                }
            }
        } catch (_: Cancelled) {
            interrupted = "Stopped before every section was checked."
        } catch (_: InterruptedException) {
            interrupted = "Stopped before every section was checked."
        } catch (_: LinkGate.Yield) {
            interrupted = "Paused: another band task needed the link."
        }
        wanted.filter { it !in reports }.forEach { reports[it] = Report(it, Verdict.SKIPPED, "not checked") }
        return Result(wanted.map { reports.getValue(it) }, interrupted)
    }

    private fun checkOne(s: BandSection, files: BandFiles, range: (Int, Int) -> Unit, songs: List<MusicBand.Slot>?, pause: (Long) -> Unit): Report = when (s) {
        BandSection.APPS -> checkApps(files, range, pause)
        BandSection.TILES -> checkTiles(files, range)
        BandSection.SHORTCUTS -> checkShortcuts(files, range)
        BandSection.PLAYLISTS -> checkPlaylists(files, range, songs ?: caches.music()?.slots)
        BandSection.MAPS -> checkMaps(files, range)
        BandSection.FACE -> checkFace(files)
        BandSection.LIBS -> checkLibs(files, range)
        BandSection.MUSIC -> throw IllegalStateException("music is checked in its own sessions")
    }

    private fun plural(n: Int, one: String, many: String = one + "s") = "$n ${if (n == 1) one else many}"

    // ---- hub apps ----

    private fun checkApps(files: BandFiles, range: (Int, Int) -> Unit, pause: (Long) -> Unit): Report {
        val table = BandInstall.list(files, pause) { done -> between(files); range(done, BandInstall.SLOTS + 1) }
        val slots = BandInstall.decodeHubOrder(files.read(BandInstall.HUB_ORDER, 64))
        range(BandInstall.SLOTS + 1, BandInstall.SLOTS + 1)
        val order = BandApps.orderFromBand(table, slots)
        val cached = caches.apps()
        val slotDiffs = if (cached == null) 0 else tableDifferences(cached, table)
        val installed = order.toSet()
        val cachedOrder = caches.appOrder()
        val dirty = caches.appOrderDirty()
        // The screen's order may also list catalog apps that are not installed; only the installed ones are compared.
        val orderDiffers = !dirty && cachedOrder != null && cachedOrder.filter { it in installed } != order
        caches.saveApps(table, if (dirty) null else order)
        val count = table.count { it?.name != null }
        return when {
            cached == null -> Report(BandSection.APPS, Verdict.OK, "OK, ${plural(count, "app")} on the band (no earlier copy; saved)")
            slotDiffs == 0 && !orderDiffers -> Report(BandSection.APPS, Verdict.OK, "OK, ${plural(count, "app")}" + if (dirty) "; your unsaved hub order was kept" else "")
            else -> Report(BandSection.APPS, Verdict.FIXED,
                (if (slotDiffs > 0) "${plural(slotDiffs, "slot")} differed" else "the hub order differed") + (if (slotDiffs > 0 && orderDiffers) " and the hub order" else "") + ", fixed",
                slotDiffs + if (orderDiffers) 1 else 0)
        }
    }

    // ---- tiles and shortcuts ----

    private fun checkTiles(files: BandFiles, range: (Int, Int) -> Unit): Report {
        range(0, 1)
        val raw = files.read(BandInstall.TILES_CFG, BandInstall.READ_LIMIT)
        val real = if (raw == null) BandInstall.TILE_DEFAULTS else BandInstall.decodeTilesCfg(raw)
        return config(BandSection.TILES, real, raw == null, caches.tiles(), caches.tilesDirty(), caches::saveTiles, "tile settings")
    }

    private fun checkShortcuts(files: BandFiles, range: (Int, Int) -> Unit): Report {
        range(0, 1)
        val raw = files.read(BandInstall.SHORTCUTS_CFG, BandInstall.READ_LIMIT)
        val real = if (raw == null) List(BandInstall.SHORTCUT_COUNT) { BandInstall.SHORTCUT_NONE } else BandInstall.decodeShortcutsCfg(raw)
        return config(BandSection.SHORTCUTS, real, raw == null, caches.shortcuts(), caches.shortcutsDirty(), caches::saveShortcuts, "shortcut cells")
    }

    private fun config(s: BandSection, real: List<Int>, missing: Boolean, cached: List<Int>?, dirty: Boolean, save: (List<Int>) -> Unit, noun: String): Report {
        val note = if (missing) " (no file on the band: its defaults)" else ""
        if (dirty) return Report(s, Verdict.OK, "unsaved changes on the screen were kept; the band holds ${if (cached == real) "the same" else "other"} $noun$note")
        val diffs = if (cached == null) 0 else real.indices.count { cached.getOrNull(it) != real[it] }
        save(real)
        return when {
            cached == null -> Report(s, Verdict.OK, "OK$note (no earlier copy; saved)")
            diffs == 0 -> Report(s, Verdict.OK, "OK$note")
            else -> Report(s, Verdict.FIXED, "${plural(diffs, "setting")} differed, fixed$note", diffs)
        }
    }

    // ---- music and playlists ----

    private fun checkMusic(list: List<MusicBand.Slot>): Report {
        val cached = caches.music()
        val diffs = if (cached == null) 0 else musicDifferences(cached.slots, list)
        caches.saveMusic(list)
        val songs = list.count { it.state == MusicBand.State.TRACK }
        return when {
            cached == null -> Report(BandSection.MUSIC, Verdict.OK, "OK, ${plural(songs, "song")} on the band (no earlier list; saved)")
            diffs == 0 -> Report(BandSection.MUSIC, Verdict.OK, "OK, ${plural(songs, "song")}" + if (cached.stale) " (the list is no longer marked as changed)" else "")
            else -> Report(BandSection.MUSIC, Verdict.FIXED, "${plural(diffs, "song")} differed, fixed", diffs)
        }
    }

    private fun checkPlaylists(files: BandFiles, range: (Int, Int) -> Unit, songs: List<MusicBand.Slot>?): Report {
        range(0, 1)
        val raw = files.read(MusicPlaylists.PATH, MusicPlaylists.MAX_BYTES, range)
        val lists = if (raw == null) emptyList() else MusicPlaylists.decode(raw)
        caches.playlistsRead(if (raw == null) null else lists)
        if (lists.isEmpty()) return Report(BandSection.PLAYLISTS, Verdict.OK, if (raw == null) "OK, no playlists file on the band" else "OK, no playlists")
        val entries = lists.sumOf { it.songs.size }
        val bad = if (songs == null) 0 else lists.sumOf { l -> l.songs.count { e -> songs.firstOrNull { it.slot == e.slot }?.let { it.state != MusicBand.State.TRACK || (it.fingerprint != null && it.fingerprint != e) } ?: true } }
        return if (bad == 0) Report(BandSection.PLAYLISTS, Verdict.OK, "OK, ${plural(lists.size, "playlist")} with ${plural(entries, "song")}")
        else Report(BandSection.PLAYLISTS, Verdict.ATTENTION, "${plural(lists.size, "playlist")}; ${plural(bad, "entry", "entries")} no longer match a song on the band (the band skips them)", bad)
    }

    // ---- maps, face, libraries ----

    private fun checkMaps(files: BandFiles, range: (Int, Int) -> Unit): Report {
        val raw = files.read(MapSlots.PATH, MapSlots.SIZE, range)
        val names = if (raw == null) List<String?>(4) { null } else MapSlots.decode(raw).map { it?.name }
        val cached = caches.mapNames()
        val diffs = if (cached == null) 0 else names.indices.count { cached.getOrNull(it) != names[it] }
        caches.saveMapNames(names)
        val used = names.count { it != null }
        val note = if (raw == null) " (no map index on the band)" else ""
        return when {
            cached == null -> Report(BandSection.MAPS, Verdict.OK, "OK, ${plural(used, "map slot")} in use$note (no earlier copy; saved)")
            diffs == 0 -> Report(BandSection.MAPS, Verdict.OK, "OK, ${plural(used, "map slot")} in use$note")
            else -> Report(BandSection.MAPS, Verdict.FIXED, "${plural(diffs, "slot name")} differed, fixed", diffs)
        }
    }

    private fun checkFace(files: BandFiles): Report {
        val before = caches.faceId()
        val id = caches.refreshFace(files)
        return if (before == null || before == id) Report(BandSection.FACE, Verdict.OK, "OK, face $id" + if (before == null) " (no earlier picture; saved)" else "")
        else Report(BandSection.FACE, Verdict.FIXED, "the face changed from $before to $id, picture updated", 1)
    }

    private fun checkLibs(files: BandFiles, range: (Int, Int) -> Unit): Report {
        val records = caches.libRecords()
        if (records.isEmpty()) return Report(BandSection.LIBS, Verdict.OK, "OK, nothing was pushed from this phone")
        var diffs = 0; var done = 0
        for ((id, record) in records) {
            between(files)
            val lib = BandLibs.find(id) ?: continue
            val data = files.read(lib.path, lib.maxBytes) { d, t -> range(done * 100 + (if (t > 0) (d.toLong() * 100 / t).toInt() else 0), records.size * 100) }
            done++
            if (data == null || data.size != record.size || BandInstall.sha256(data) != record.sha256) { diffs++; caches.dropLib(id) }
        }
        return if (diffs == 0) Report(BandSection.LIBS, Verdict.OK, "OK, ${plural(records.size, "pushed file")} match")
        else Report(BandSection.LIBS, Verdict.FIXED, "${plural(diffs, "pushed file")} no longer match${if (diffs == 1) "es" else ""} the band, record dropped", diffs)
    }

    companion object {
        /** How many of the 16 slots hold something else than [cached] says (name, size or hash). */
        fun tableDifferences(cached: List<BandInstall.Slot?>, real: List<BandInstall.Slot?>): Int =
            maxOf(cached.size, real.size).let { n -> (0 until n).count { cached.getOrNull(it) != real.getOrNull(it) } }

        private fun trackOf(s: MusicBand.Slot?) = if (s?.state == MusicBand.State.TRACK) s.track else null

        /** True when both describe the same slot content as far as the phone cares: the same song (title, artist, codec, length, size, playlist fingerprint when both have one), or both not a song. */
        fun sameSong(a: MusicBand.Slot?, b: MusicBand.Slot?): Boolean {
            val ta = trackOf(a); val tb = trackOf(b)
            if (a == null || b == null || ta == null || tb == null) {
                // Not both songs: the same when neither is a song and they are both missing or empty, or both unplayable files of one size.
                if (ta != null || tb != null) return false
                val ua = a?.state == MusicBand.State.UNPLAYABLE; val ub = b?.state == MusicBand.State.UNPLAYABLE
                return ua == ub && (!ua || a!!.fileBytes == b!!.fileBytes)
            }
            return a.fileBytes == b.fileBytes && ta.title == tb.title && ta.artist == tb.artist && ta.codec == tb.codec && ta.frames == tb.frames && ta.complete == tb.complete &&
                (a.fingerprint == null || b.fingerprint == null || a.fingerprint == b.fingerprint)
        }

        /** How many slots of the music listing differ ([MusicBand.list] drops the missing files at the end, so a slot beyond one list's end counts as empty). */
        fun musicDifferences(cached: List<MusicBand.Slot>, real: List<MusicBand.Slot>): Int =
            maxOf(cached.size, real.size).let { n -> (0 until n).count { !sameSong(cached.getOrNull(it), real.getOrNull(it)) } }
    }
}
