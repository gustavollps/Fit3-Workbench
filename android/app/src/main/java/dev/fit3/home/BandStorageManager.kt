package dev.fit3.home

import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

/**
 * Companion side of the Storage manager band app (watch/stmfile.h owns the layouts; docs/storage-manager.md): listing of /user and /nand, plus delete, rename/move and upload folders under /user.
 * The companion writes the fixed request file [REQ_PATH] and polls the fixed result file [RES_PATH]; both carry a CRC-32 and the result echoes the request's `seq`.
 * The band app must be open on the band, otherwise no answer arrives ([NotOpen]). Blocking; run off the main thread.
 */
object BandStorageManager {
    const val REQ_PATH = "/user/stm.req"
    const val RES_PATH = "/user/stm.res"
    const val REQ_SIZE = 76
    const val PATH_MAX = 59
    const val RES_HEAD = 40
    const val RES_MAX = 40 + 32 * (6 + 40) + 4
    const val OP_LIST = 1
    const val OP_SIZE = 2
    const val OP_DELETE = 3
    const val OP_MKUP = 4
    const val OP_MKDIR = 5
    /** Rename/move one file (STQ2 request, [REQ2_SIZE] bytes: watch/stmfile.h `STM_OP_MOVE`, `stm_req_build_move`). */
    const val OP_MOVE = 6
    /** SHA-256 of one whole file on the band (watch/stmfile.h `STM_OP_HASH`); the answer comes when the band's job ends, so [hash] polls for minutes. */
    const val OP_HASH = 7
    const val DIGEST_BYTES = 32
    const val REQ2_SIZE = 136
    /** The one folder the companion uploads into (the band creates it on request, [OP_MKUP]); files there are named by [uploadName]. */
    const val UPLOAD_DIR = "/user/uploads"
    const val UPLOAD_MAX = 4 * 1024 * 1024
    const val UPLOAD_FILES_MAX = 32
    const val UPLOAD_NAME_MAX = 40
    /** Folder levels below [UPLOAD_DIR] (mirror of STM_MKDIR_DEPTH) and folders per folder (phone-side cap). */
    const val FOLDER_DEPTH_MAX = 3
    const val FOLDERS_MAX = 16
    /** The largest file the Storage tab saves to the phone (held in memory while it is read). */
    const val DOWNLOAD_MAX = 16 * 1024 * 1024
    /** Free space on /user that must remain after an upload, so a send can never fill the volume. */
    const val UPLOAD_FREE_MARGIN = 8L * 1024 * 1024
    val ROOTS = listOf("/user", "/nand")
    /** The device ([ROOTS]) that holds [p]. */
    fun rootOf(p: String): String? = ROOTS.firstOrNull { p == it || p.startsWith("$it/") }

    /** The band did not answer: the Storage manager is probably not open on the band. */
    class NotOpen : Exception("The Storage manager is not answering. Open it on the band, keep it on screen, and try again.")
    class Refused(val status: Int, val code: Int) : Exception(when (status) {
        1 -> "The band rejected the request (damaged)."
        2 -> "The band refuses this path."
        3 -> "The band could not open this folder (code $code)."
        5 -> "This firmware does not support browsing."
        6 -> "The band found no such file (it may already be gone)."
        7 -> "The band tried to delete the file but it is still there (code $code)."
        8 -> "The band could not create the folder (code $code)."
        9 -> "A file with the new name already exists on the band."
        10 -> "The band tried to move the file but could not confirm it (code $code)."
        4 -> "This Storage manager version cannot hash files: update it on the band (1.6 or newer)."
        11 -> "The Storage manager is busy hashing another file."
        12 -> "The band could not read the whole file to the end (code $code)."
        else -> "The band answered with status $status."
    })

    /** A refusal made on the phone before or after a band session, with the text to show. */
    class Blocked(message: String) : Exception(message)

    data class Entry(val name: String, val dir: Boolean, val size: Long, val cut: Boolean, val failed: Boolean, val other: Boolean)
    data class Result(val seq: Long, val status: Int, val op: Int, val offset: Int, val count: Int, val total: Int, val flags: Int, val code: Int,
                      val dirSize: Long, val treeSum: Long, val visited: Long, val entries: List<Entry>, val digest: ByteArray? = null) {
        val more get() = flags and 1 != 0
        val scanCapped get() = flags and 2 != 0
        val partial get() = flags and 4 != 0
    }
    data class Listing(val path: String, val entries: List<Entry>, val dirSize: Long, val capped: Boolean)
    data class Tree(val path: String, val sum: Long, val dirSize: Long, val visited: Long, val partial: Boolean)

    fun crc(b: ByteArray, len: Int): Long = CRC32().also { it.update(b, 0, len) }.value

    /** True for a path the band accepts: /user or /nand and below, printable ASCII, no empty, "." or ".." segment, no trailing slash, at most [PATH_MAX]. */
    fun pathOk(p: String): Boolean {
        if (p.length > PATH_MAX || p.any { it.code !in 0x21..0x7e }) return false
        val root = ROOTS.firstOrNull { p == it || p.startsWith("$it/") } ?: return false
        return p.length == root.length || p.substring(root.length + 1).split('/').none { it.isEmpty() || it == "." || it == ".." }
    }
    private val PROTECTED = listOf("/user/hub", "/user/ota")
    private val PROTECTED_FILES = setOf(REQ_PATH, RES_PATH, "/user/space.txt")
    /** Mirror of the band's delete rule (watch/stmfile.h stm_del_ok): a file under /user, never the app slots (/user/hub), the firmware package (/user/ota) or the Storage manager's own files. The band decides; this only hides the button. */
    fun deletable(p: String): Boolean = pathOk(p) && p.startsWith("/user/") && p !in PROTECTED_FILES && PROTECTED.none { p == it || p.startsWith("$it/") }

    /** Mirror of the band's move rule (watch/stmfile.h `stm_mv_ok`, the delete rule on both paths, and the two paths differ). The band decides. */
    fun movable(from: String, to: String): Boolean = from != to && deletable(from) && deletable(to)

    /** MOVE: rename [from] to [to] (a file; [to] must not exist and its folder must). The band checks that the old name is gone and the new one has the same size. */
    fun move(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, from: String, to: String, seq: Long) {
        require(movable(from, to)) { "not movable" }
        call(read, write, pause, seq, OP_MOVE, 0, from, tries = 20, to = to)
    }

    /** A band-safe name for a picked file: ASCII letters, digits, dot, dash and underscore only, at most [UPLOAD_NAME_MAX] characters (the extension is kept), never empty or starting with a dot. */
    fun uploadName(display: String): String {
        val clean = display.substringAfterLast('/').map { if (it in 'a'..'z' || it in 'A'..'Z' || it in '0'..'9' || it == '.' || it == '-' || it == '_') it else '_' }.joinToString("").trimStart('.')
        if (clean.isEmpty() || clean.all { it == '_' }) return "file"
        if (clean.length <= UPLOAD_NAME_MAX) return clean
        val dot = clean.lastIndexOf('.'); val ext = if (dot > 0 && clean.length - dot <= 9) clean.substring(dot) else ""
        return clean.substring(0, UPLOAD_NAME_MAX - ext.length) + ext
    }

    enum class UploadProblem { EMPTY, TOO_BIG, TOO_MANY, NO_SPACE, SPACE_UNKNOWN }
    /** Why [size] bytes named [name] must not be sent now, or null. [existing] are the names already in the upload folder (same name = replaced, so it does not count against the file limit), [userFree] the band's free bytes on /user. */
    fun uploadProblem(size: Long, name: String, existing: Set<String>, userFree: Long?): UploadProblem? = when {
        size <= 0 -> UploadProblem.EMPTY
        size > UPLOAD_MAX -> UploadProblem.TOO_BIG
        name !in existing && existing.size >= UPLOAD_FILES_MAX -> UploadProblem.TOO_MANY
        userFree == null -> UploadProblem.SPACE_UNKNOWN
        size + UPLOAD_FREE_MARGIN > userFree -> UploadProblem.NO_SPACE
        else -> null
    }

    fun delete(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, path: String, seq: Long) {
        require(deletable(path)) { "not deletable" }
        call(read, write, pause, seq, OP_DELETE, 0, path, tries = 20)
    }
    /** Asks the open app to make sure [UPLOAD_DIR] exists (idempotent). */
    fun makeUploadDir(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, seq: Long) {
        call(read, write, pause, seq, OP_MKUP, 0, UPLOAD_DIR, tries = 20)
    }

    fun inUploads(p: String) = p == UPLOAD_DIR || p.startsWith("$UPLOAD_DIR/")
    /** Where a send from folder [dir] goes: the folder itself inside the upload tree, otherwise [UPLOAD_DIR]. */
    fun uploadTarget(dir: String) = if (inUploads(dir)) dir else UPLOAD_DIR
    /** Folder levels of [p] below [UPLOAD_DIR] (0 for the upload folder itself). */
    fun uploadDepth(p: String) = if (p == UPLOAD_DIR) 0 else p.removePrefix("$UPLOAD_DIR/").split('/').size
    /** True when a new folder may be made inside [dir]: in the upload tree and not already at the deepest level. */
    fun canMakeFolderIn(dir: String) = inUploads(dir) && uploadDepth(dir) < FOLDER_DEPTH_MAX
    /** A band-safe folder name typed by the user ([uploadName] rules), or null when nothing usable was typed. */
    fun folderName(typed: String): String? = typed.trim().takeIf { it.isNotEmpty() }?.let(::uploadName)?.takeIf { it != "file" || typed.trim() == "file" }
    /** MKDIR: one new folder below [UPLOAD_DIR]; [path] is the full folder path. Idempotent on the band. */
    fun makeFolder(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, path: String, seq: Long) {
        require(canMakeFolderIn(path.substringBeforeLast('/')) && path.substringAfterLast('/').isNotEmpty()) { "not creatable" }
        call(read, write, pause, seq, OP_MKDIR, 0, path, tries = 20)
    }
    /** True for a folder MKDIR accepts outside the upload tree: [BandFiles.APPDATA_DIR] or one folder directly below it (watch/stmfile.h `stm_mkdir_ok`). */
    fun appFolder(p: String) = p == BandFiles.APPDATA_DIR || p.startsWith("${BandFiles.APPDATA_DIR}/") && p.substringAfter("${BandFiles.APPDATA_DIR}/").let { n -> FOLDER_NAME.matches(n) }
    private val FOLDER_NAME = Regex("[A-Za-z0-9_-][A-Za-z0-9_.-]{0,40}")
    /** MKDIR of an app data folder ([appFolder]) for the data migration, which moves files into it. Idempotent on the band; the parent must exist. */
    fun makeAppFolder(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, path: String, seq: Long, tries: Int = 20) {
        require(appFolder(path)) { "not an app folder" }
        call(read, write, pause, seq, OP_MKDIR, 0, path, tries = tries)
    }

    /**
     * Runs [block] (a file-service write into an app data folder); when the band answers that the folder is missing ([BandFiles.AppDataFolderMissing]),
     * asks the Storage manager to create [BandFiles.APPDATA_DIR] and that folder (a short wait: about [FOLDER_TRIES] x 300 ms each) and runs [block] once more.
     * When the Storage manager does not answer or refuses (not open on the band, or older than [MIN_VERSION]), [AppFolderStillMissing] says what to do.
     */
    fun <T> withAppFolder(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, app: String, block: () -> T): T = try { block() } catch (e: BandFiles.AppDataFolderMissing) {
        if (!appFolder(e.folder)) throw e
        val seq = Seq()
        try {
            makeAppFolder(read, write, pause, BandFiles.APPDATA_DIR, seq.next(), FOLDER_TRIES)
            makeAppFolder(read, write, pause, e.folder, seq.next(), FOLDER_TRIES)
        } catch (_: NotOpen) { throw AppFolderStillMissing(e.folder, app) } catch (_: Refused) { throw AppFolderStillMissing(e.folder, app) }
        block()
    }
    const val FOLDER_TRIES = 6
    /** The app folder is missing and the Storage manager could not create it: open either app on the band, then try again. Nothing was sent. */
    class AppFolderStillMissing(val folder: String, app: String) : BandFiles.WriteNotStarted(
        "The band has no $folder folder yet. On the band, open $app once, or open Storage manager and keep it on screen (the companion then creates the folder), then try again.")

    /**
     * The first Storage manager build with MOVE and app-folder MKDIR (watch/app-versions.json "Storage manager"). An older build ignores those requests
     * (STQ2 unknown, or MKDIR refused), so the companion asks for an update first. A build this companion does not know (null) is let through: a development build.
     */
    const val MIN_VERSION = "1.5"
    fun capable(version: String?) = version == null || BandMigration.versionAtLeast(version, MIN_VERSION)

    /** True for a file the Storage tab can save to the phone: under /user (the band's file service reads nothing else), and small enough to hold. */
    fun downloadable(p: String, size: Long) = pathOk(p) && p.startsWith("/user/") && size in 1..DOWNLOAD_MAX

    /**
     * The folders the simple (not Advanced) view of the Storage tab shows, as the only rows of its top folder [SIMPLE_TOP]: the ones our band apps write.
     * [ROOTS] is the Advanced view.
     * Docs: docs/storage-manager.md "Simple and Advanced view".
     */
    val APP_ROOTS = listOf(BandFiles.HUB_DIR, BandFiles.APPDATA_DIR, UPLOAD_DIR)
    const val SIMPLE_TOP = "/user"
    /** True when [p] can be shown in that view: anything below [ROOTS] in Advanced; [SIMPLE_TOP] itself and the [APP_ROOTS] trees in the simple view. */
    fun visible(p: String, advanced: Boolean) = !advanced && p == SIMPLE_TOP || (if (advanced) ROOTS else APP_ROOTS).any { p == it || p.startsWith("$it/") }
    /** The folder above [p], or null at the top of the view (Up stops there). */
    fun parent(p: String, advanced: Boolean = true): String? = if (p in ROOTS || !visible(p, advanced)) null else p.substringBeforeLast('/')
    /** The size of a [simpleTop] row before /user was read (or when the band has no such folder yet). */
    const val SIZE_UNKNOWN = -1L
    /** The rows of [SIMPLE_TOP] in the simple view: always the [APP_ROOTS], with the band's figures when [read] (a listing of /user) has them, and nothing else of /user. */
    fun simpleTop(read: Listing?): List<Entry> = APP_ROOTS.map { p ->
        val name = p.substringAfterLast('/')
        read?.entries?.firstOrNull { it.dir && it.name == name } ?: Entry(name, dir = true, size = SIZE_UNKNOWN, cut = false, failed = false, other = false)
    }
    fun child(p: String, name: String) = "$p/$name"

    fun request(seq: Long, op: Int, offset: Int, path: String): ByteArray {
        require(pathOk(path)) { "bad path" }
        val b = ByteBuffer.allocate(REQ_SIZE).order(ByteOrder.LITTLE_ENDIAN)
        b.put("STQ1".toByteArray(Charsets.US_ASCII)).putInt(seq.toInt()).put(op.toByte()).put(0).putShort(offset.toShort())
        b.put(path.toByteArray(Charsets.US_ASCII)); b.position(72)
        b.putInt(crc(b.array(), 72).toInt())
        return b.array()
    }

    /** The STQ2 request (MOVE only): magic, seq, op, flags 0, offset 0, old path at 12 (60 bytes), new path at 72 (60 bytes), CRC-32 of bytes 0..131 at 132. */
    fun request2(seq: Long, from: String, to: String): ByteArray {
        require(pathOk(from) && pathOk(to)) { "bad path" }
        val b = ByteBuffer.allocate(REQ2_SIZE).order(ByteOrder.LITTLE_ENDIAN)
        b.put("STQ2".toByteArray(Charsets.US_ASCII)).putInt(seq.toInt()).put(OP_MOVE.toByte()).put(0).putShort(0)
        b.put(from.toByteArray(Charsets.US_ASCII)); b.position(72)
        b.put(to.toByteArray(Charsets.US_ASCII)); b.position(132)
        b.putInt(crc(b.array(), 132).toInt())
        return b.array()
    }

    /** The result in [d], or null for anything damaged or half written (a read that overlapped the band's write fails the CRC and is simply read again). */
    fun parse(d: ByteArray?): Result? {
        if (d == null || d.size < RES_HEAD + 4 || d.size > RES_MAX || String(d, 0, 4, Charsets.US_ASCII) != "STR1") return null
        val b = ByteBuffer.wrap(d).order(ByteOrder.LITTLE_ENDIAN)
        if (b.getInt(d.size - 4).toLong() and 0xffffffffL != crc(d, d.size - 4)) return null
        fun u32(at: Int) = b.getInt(at).toLong() and 0xffffffffL
        fun u16(at: Int) = b.getShort(at).toInt() and 0xffff
        val count = u16(12)
        val ents = ArrayList<Entry>(); var at = RES_HEAD
        var digest: ByteArray? = null
        if (d[9].toInt() == OP_HASH && d[8].toInt() == 0) {          // a HASH answer: the 32-byte digest follows the head, no entries
            if (count != 0 || d.size != RES_HEAD + DIGEST_BYTES + 4) return null
            digest = d.copyOfRange(RES_HEAD, RES_HEAD + DIGEST_BYTES); at += DIGEST_BYTES
        }
        repeat(count) {
            if (at + 6 > d.size - 4) return null
            val fl = d[at].toInt() and 0xff; val nl = d[at + 1].toInt() and 0xff; val size = u32(at + 2); at += 6
            if (at + nl > d.size - 4) return null
            ents += Entry(String(d, at, nl, Charsets.US_ASCII), fl and 1 != 0, size, fl and 2 != 0, fl and 4 != 0, fl and 8 != 0); at += nl
        }
        if (at != d.size - 4) return null
        return Result(u32(4), d[8].toInt() and 0xff, d[9].toInt() and 0xff, u16(10), count, u16(14), u16(16), b.getShort(18).toInt(),
            u32(20) or (u32(24) shl 32), u32(28), u32(32), ents, digest)
    }

    /**
     * One request: write it, then read the result file until its echo matches [seq]. A stale result (older seq) or a damaged read is read again, up to [tries] times
     * [pauseMs] apart (the band polls every 400 ms). No match in time is [NotOpen]; a non-zero status is [Refused].
     */
    fun call(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, seq: Long, op: Int, offset: Int, path: String,
             tries: Int = 12, pauseMs: Long = 300, to: String? = null): Result {
        write(REQ_PATH, if (to != null) request2(seq, path, to) else request(seq, op, offset, path))
        repeat(tries) {
            pause(pauseMs)
            val r = parse(runCatching { read(RES_PATH, RES_MAX) }.getOrNull())
            if (r != null && r.seq == (seq and 0xffffffffL) && r.op == op) { if (r.status != 0) throw Refused(r.status, r.code); return r }
        }
        throw NotOpen()
    }

    /** Is the Storage manager open? One cheap listing, answered in a second or two; a refusal still proves it is there. Throws [NotOpen] after about 6 s, so a long [hash] wait never starts against a closed app. */
    fun ping(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, seq: Long) {
        try { call(read, write, pause, seq, OP_LIST, 0, "/user", tries = 20) } catch (_: Refused) { }
    }

    /** What the band computed for one file: [sha256] hex, the bytes it read, the size it saw, how long it took, and whether it saw the end of the file after the last byte. */
    data class Hash(val sha256: String, val bytes: Long, val size: Long, val elapsedMs: Long, val eof: Boolean)

    /**
     * SHA-256 of [path] computed on the band (no bytes cross the link). The band answers once, when the job ends, so this waits up to [tries] x [pauseMs]
     * (default 45 minutes, the band's own limit). A BUSY answer carries the running job's seq, so it never matches and the request was not executed: the wait ends in [NotOpen]. Anything else non-zero is [Refused].
     */
    fun hash(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, path: String, seq: Long,
             tries: Int = 1350, pauseMs: Long = 2000, progress: (Int) -> Unit = {}): Hash {
        val r = call(read, write, pause, seq, OP_HASH, 0, path, tries = tries, pauseMs = pauseMs)
        val dg = r.digest ?: throw Refused(1, 0)
        return Hash(dg.joinToString("") { "%02x".format(it.toInt() and 0xff) }, r.dirSize, r.visited, r.treeSum, r.flags and 8 != 0)
    }

    /** Every entry of [path], page after page (in the band's order; [sorted] orders them for the view). */
    fun list(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, path: String, nextSeq: () -> Long, maxPages: Int = 40): Listing {
        val all = ArrayList<Entry>(); var offset = 0; var first: Result? = null; var capped = false
        repeat(maxPages) {
            val r = call(read, write, pause, nextSeq(), OP_LIST, offset, path)
            if (first == null) first = r
            all += r.entries; capped = capped || r.scanCapped; offset += r.count
            if (!r.more || r.count == 0) return Listing(path, all, first!!.dirSize, capped)
        }
        return Listing(path, all, first!!.dirSize, true)
    }
    enum class Sort { SIZE, NAME }
    /** Folders first, then files; inside each group [Sort.SIZE]: largest first when [desc], ties by name; [Sort.NAME]: A to Z (Z to A when [desc]) ignoring case, ties by exact name. Default direction: size descending, name ascending. */
    fun sorted(e: List<Entry>, by: Sort = Sort.SIZE, desc: Boolean = by == Sort.SIZE): List<Entry> = e.sortedWith(compareBy<Entry> { !it.dir }.then(when (by) {
        Sort.SIZE -> (if (desc) compareByDescending<Entry> { it.size } else compareBy<Entry> { it.size }).thenBy { it.name }
        Sort.NAME -> (if (desc) compareBy<Entry, String>(String.CASE_INSENSITIVE_ORDER) { it.name }.reversed() else compareBy<Entry, String>(String.CASE_INSENSITIVE_ORDER) { it.name }).thenBy { it.name }
    }))

    /** Listings and folder sums already read, by path, with the time they were read. In memory only: a band's folders change, so a copy is shown as a copy and Refresh reads again. */
    class Cache {
        data class Item(val listing: Listing, val tree: Tree?, val readAt: Long)
        private val m = HashMap<String, Item>()
        @Synchronized fun get(path: String): Item? = m[path]
        @Synchronized fun putListing(l: Listing, now: Long) { m[l.path] = Item(l, null, now) }   // a fresh listing drops the older sum of the same folder
        @Synchronized fun putTree(t: Tree) { m[t.path]?.let { m[t.path] = it.copy(tree = t) } }
        @Synchronized fun clear() = m.clear()
        @Synchronized fun size() = m.size
    }

    fun tree(read: (String, Int) -> ByteArray?, write: (String, ByteArray) -> Unit, pause: (Long) -> Unit, path: String, seq: Long): Tree =
        call(read, write, pause, seq, OP_SIZE, 0, path, tries = 40).let { Tree(path, it.treeSum, it.dirSize, it.visited, it.partial) }

    /** The sequence for the next request: never 0 and different from the last result still sitting in the band's file. */
    class Seq(start: Long = (System.currentTimeMillis() and 0x7fffffffL) or 1L) { private var n = start; fun next(): Long { n = (n + 1) and 0xffffffffL; if (n == 0L) n = 1; return n } }
}
