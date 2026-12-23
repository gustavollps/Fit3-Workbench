package dev.fit3.home

import android.content.Context

/**
 * Moving a band app's data from an older layout to the layout of a newer build, done from the companion through the Storage manager band app
 * ([BandStorageManager.move], [BandStorageManager.delete]; docs/storage-manager.md "Data migration"). The band app itself carries no migration code.
 *
 * Each [Spec] names the app, the first build with the new layout ([Spec.since]) and how old file names map to new paths. The plan is always made
 * again from a fresh LIST of /user and of the app's folder, so an interrupted run is resumed by running it again; nothing is stored on the band.
 * The per-app [State] lives in the companion's SharedPreferences; it is armed when the band holds a build at or past [Spec.since].
 */
object BandMigration {
    enum class State { UNKNOWN, PENDING, NONE, DONE }

    /** One old file: [to] null deletes it (data the new build no longer uses). [slot]: the Music slot number, for a readable conflict name. */
    data class Item(val from: String, val to: String?, val slot: Int? = null)

    /**
     * [autoReplace]: names in [dir] that the new build writes on its first open as plain view state (active slot, view mode); an old file of that name
     * replaces it without a conflict question, since only the old one carries the user's choice.
     * [keepNew]: names in [dir] of files the companion installs (a codec), not user data: when the new file exists the old one is deleted, without a question.
     */
    class Spec(val app: String, val since: String, val dir: String, val marker: String, val autoReplace: Set<String> = emptySet(), val keepNew: Set<String> = emptySet(), private val map: (String) -> Item?) {
        /** The items for the files named [names] directly in /user (anything that does not belong to this app is ignored, and so is any path the Storage manager would refuse). */
        fun items(names: Collection<String>): List<Item> = names.mapNotNull(map)
            .filter { it.to == null && BandStorageManager.deletable(it.from) || it.to != null && it.to.startsWith("$dir/") && BandStorageManager.movable(it.from, it.to) }
            .sortedWith(compareBy<Item>({ it.to == null }, { it.slot == null }, { it.slot ?: 0 }, { it.from }))
        val key get() = "$app@$since"
    }

    private val SONG = Regex("music(\\d{3})\\.f3sb")
    /** The Opus codec plugin ([BandLibs] "opuscodec"): same file name in /user and in the Music folder. */
    private const val CODEC = "opuscodec.f3x"
    private val MUSIC_FILES = mapOf("musicidx.bin" to "idx.bin", "musiclists.bin" to "lists.bin", "musicrefresh.bin" to "refresh.bin",
        "musichash.bin" to "hash.bin", "musicaddr.txt" to "addr.txt", CODEC to CODEC)

    /**
     * Music: the files the builds before the app-data folder kept in /user (watch/musicdir.h `MUSIC_DIR` is the new folder). [Spec.since] is the
     * first Music build with everything in that folder. 1.31 was the first with the folder and without the on-band mover (watch/app-versions.json, sha256 a11e7acf...; 1.25 to 1.30
     * are unbundled development builds of this work, inference); 1.34 also loads the Opus codec from that folder (watch/opusrt.h `OR_PLUGIN_PATH`), so
     * it is [Spec.since] now: a band whose songs were already moved is asked once more, for the codec. A band still on an older layout never arms.
     */
    val MUSIC = Spec("Music", "1.34", MusicTransfer.DIR, "/user/musicidx.bin", keepNew = setOf(CODEC)) { name ->
        val dir = MusicTransfer.DIR
        SONG.matchEntire(name)?.let { m -> m.groupValues[1].toInt().takeIf { it < MusicTransfer.SLOTS }?.let { n -> Item("/user/$name", MusicTransfer.path(n), n) } }
            ?: MUSIC_FILES[name]?.let { Item("/user/$name", "$dir/$it") }
            ?: if (name == "musiclog.txt") Item("/user/$name", null) else null
    }

    /** A spec that moves the named files from /user into [dir] under the same base name. */
    private fun sameName(app: String, since: String, dir: String, marker: String, autoReplace: Set<String> = emptySet(), extra: (String) -> Item? = { null }, names: (String) -> Boolean) =
        Spec(app, since, dir, marker, autoReplace) { name -> if (names(name)) Item("/user/$name", "$dir/$name") else extra(name) }

    private val MAP_FILES = Regex("map[234]?\\.bin|maprefs[234]?\\.bin|map(slots|active|multi|cfg|gps|pos|view|step|route|routest)\\.bin")
    private val PHOTO_FILES = Regex("photo\\d\\.bin|photost\\.bin|photocfg\\.bin")
    private val WHATSAPP_FILES = Regex("wac1?\\d\\.bin|wacidx\\.bin|waphoto\\.bin|waphotost\\.bin")

    /**
     * Map, Photo, WhatsApp viewer and To-do: the files their builds before the app-data folder kept in /user, moved under the same name into the app's
     * folder (watch/mapdir.h `MAP_DIR`, watch/photodir.h `PHOTO_DIR`, watch/whatsappdir.h `WHATSAPP_DIR`, watch/tododir.h `TODO_DIR`). [Spec.since] is
     * the first bundled build with that folder (watch/app-versions.json: Map 1.53 sha256 0a3ba21f..., Photo 1.12 3b862dec...,
     * WhatsApp viewer 1.18 a487e135..., To-do 1.3 4ae0634d...; the versions just before them are unbundled development builds, inference). The Map's own note /user/mapapp.txt, the Map probe's files, the notice dump
     * and /user/wa_filter.cfg stay in /user and are not matched. The marker is a file the old build or the companion always left once the app was used.
     */
    val MAP = sameName("Map", "1.53", MapSlots.DIR, "/user/mapslots.bin", setOf("mapactive.bin", "mapmulti.bin", "mapview.bin")) { MAP_FILES.matches(it) }
    /** /user/photo.bin: the single-picture file of the Photo prototype, read by no current build; deleted. */
    val PHOTO = sameName("Photo", "1.12", PhotoFrame.DIR, "/user/photost.bin", extra = { if (it == "photo.bin") Item("/user/$it", null) else null }) { PHOTO_FILES.matches(it) }
    val WHATSAPP = sameName("WhatsApp viewer", "1.18", PhotoFrame.WHATSAPP_DIR, "/user/waphotost.bin") { WHATSAPP_FILES.matches(it) }
    val TODO = sameName("To-do", "1.3", TodoFile.DIR, "/user/todo.dat") { it == "todo.dat" || it == "todo.sav" }
    val SPECS = listOf(MUSIC, MAP, PHOTO, WHATSAPP, TODO)
    fun spec(app: String) = SPECS.firstOrNull { it.app == app }

    // ---- State machine (pure) ----

    /** The banner and the red dot show while the state is not settled: armed and not yet proven empty or migrated. */
    fun showsNotice(state: State?) = state == State.UNKNOWN || state == State.PENDING

    /** After a LIST of /user: any old file means [State.PENDING]; none in a [complete] listing settles it ([State.DONE] stays DONE). An incomplete listing changes nothing. */
    fun afterListing(state: State, oldFound: Boolean, complete: Boolean): State = when {
        oldFound -> State.PENDING
        !complete -> state
        state == State.DONE -> State.DONE
        else -> State.NONE
    }

    /** After the file-service probe of [Spec.marker]: present means old data. Missing ([present] false) or unreadable (null) proves nothing: other old files can still be there. */
    fun afterMarker(state: State, present: Boolean?): State = if (present == true && state == State.UNKNOWN) State.PENDING else state

    /**
     * After a run, judged from the LIST of /user read after it: every step verified ([failed] false) and no old file left is [State.DONE], whichever
     * conflict answer was given ("Keep new" deleted the old conflicting files). A failed step or an old file still there stays [State.PENDING].
     * "Cancel" runs nothing and calls nothing here.
     */
    fun afterRun(failed: Boolean, remaining: Boolean, complete: Boolean): State = if (failed || remaining || !complete) State.PENDING else State.DONE

    /** "1.25" > "1.9": dotted numbers compared part by part; a part that is not a number counts as 0. */
    fun versionAtLeast(v: String, min: String): Boolean {
        val a = v.split('.').map { it.toIntOrNull() ?: 0 }; val b = min.split('.').map { it.toIntOrNull() ?: 0 }
        for (i in 0 until maxOf(a.size, b.size)) { val x = a.getOrElse(i) { 0 }; val y = b.getOrElse(i) { 0 }; if (x != y) return x > y }
        return true
    }

    // ---- Planning (pure) ----

    /**
     * [conflicts]: items whose new path already exists and that need the user's [Choice]; [replaced]: items whose new path exists but is [Spec.autoReplace]
     * view state (always replaced); [createDir]: the app's folder does not exist yet, so the run creates it first (Storage manager MKDIR), also when there is
     * nothing to move: a companion write into the folder (To-do sync, a Music send) then works before the band app has ever run.
     */
    data class Plan(val items: List<Item>, val conflicts: List<Item>, val replaced: List<Item> = emptyList(), val createDir: Boolean = false) { val empty get() = items.isEmpty() }
    sealed class Step {
        data class Move(val from: String, val to: String) : Step(); data class Delete(val path: String) : Step(); data class MakeDir(val path: String) : Step()
    }
    /** The one answer for all conflicts of an app: its metadata files and songs belong together. */
    enum class Choice { REPLACE, KEEP_NEW }

    /**
     * The plan from the file names in /user ([userFiles]) and in the app's folder ([targetFiles], null when the folder does not exist: [Plan.createDir]).
     * Folders and cut names are never matched. A target named in [Spec.autoReplace] is replaced without being a conflict.
     */
    fun plan(spec: Spec, userFiles: List<BandStorageManager.Entry>, targetFiles: List<BandStorageManager.Entry>?): Plan {
        val taken = targetFiles.orEmpty().filter { !it.cut }.map { BandStorageManager.child(spec.dir, it.name) }.toSet()
        val items = spec.items(userFiles.filter { !it.dir && !it.cut }.map { it.name })
            .map { if (it.to != null && it.to in taken && it.to.substringAfterLast('/') in spec.keepNew) it.copy(to = null) else it }
        val (auto, asked) = items.filter { it.to != null && it.to in taken }.partition { it.to!!.substringAfterLast('/') in spec.autoReplace }
        return Plan(items, asked, auto, targetFiles == null)
    }

    /**
     * The band requests for [plan]: the folder first when [Plan.createDir] ([BandFiles.APPDATA_DIR], then the app's folder; both idempotent), then one step per item.
     * With conflicts a [choice] is required: [Choice.REPLACE] deletes the new file then moves the old one in, [Choice.KEEP_NEW] deletes the old one.
     * [Plan.replaced] items are always replaced.
     */
    fun steps(spec: Spec, plan: Plan, choice: Choice?): List<Step> {
        require(plan.conflicts.isEmpty() || choice != null) { "conflicts need a choice" }
        val conflicted = plan.conflicts.toSet(); val replaced = plan.replaced.toSet()
        val mk = if (plan.createDir) listOf(Step.MakeDir(BandFiles.APPDATA_DIR), Step.MakeDir(spec.dir)) else emptyList()
        return mk + plan.items.flatMap { item ->
            when {
                item.to == null -> listOf(Step.Delete(item.from))
                item in replaced -> listOf(Step.Delete(item.to), Step.Move(item.from, item.to))
                item !in conflicted -> listOf(Step.Move(item.from, item.to))
                choice == Choice.REPLACE -> listOf(Step.Delete(item.to), Step.Move(item.from, item.to))
                else -> listOf(Step.Delete(item.from))
            }
        }
    }

    /**
     * "Delete old data": the folder first when [Plan.createDir], then one Delete per old file, moved or not; the data in the app's folder is not touched.
     * For a user who does not want the old data (or dismissed the migration and wants the band cleaned).
     */
    fun deleteSteps(spec: Spec, plan: Plan): List<Step> =
        (if (plan.createDir) listOf(Step.MakeDir(BandFiles.APPDATA_DIR), Step.MakeDir(spec.dir)) else emptyList()) + plan.items.map { Step.Delete(it.from) }

    /** The [BandLibs] library that is gone from the band once "Delete old data" deleted [deleted]: [plan] would have moved it to the library's path, so no newer copy is there. */
    fun lostLib(plan: Plan, deleted: String): String? = plan.items.firstOrNull { it.from == deleted }?.to?.let { to -> BandLibs.CATALOG.firstOrNull { it.path == to }?.id }

    /** The name shown for a conflict: the song title on the band (new layout slot, from the cached listing) when known, else the file name. */
    fun conflictLabel(item: Item, titles: Map<Int, String>): String =
        item.slot?.let { titles[it] }?.let { "$it (${item.to!!.substringAfterLast('/')})" } ?: item.to!!.substringAfterLast('/')

    // ---- Stored state ----

    private const val PREFS = "band_migration"
    fun state(ctx: Context, spec: Spec): State? = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString("state.${spec.key}", null)
        ?.let { s -> runCatching { State.valueOf(s) }.getOrNull() }
    fun save(ctx: Context, spec: Spec, state: State) = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString("state.${spec.key}", state.name).apply()
    fun notice(ctx: Context, app: String): Boolean = spec(app)?.let { showsNotice(state(ctx, it)) } == true

    /** Pure: the version of [spec]'s app in [table], when this companion knows the build. */
    fun installedVersion(spec: Spec, index: BandApps.Index, table: List<BandInstall.Slot?>?): String? =
        table?.firstOrNull { it?.name == spec.app }?.let { index.versionOf(spec.app, it) }

    /** Pure: the specs to arm now: no stored state, and the band holds a known build at or past [Spec.since]. */
    fun toArm(stored: (Spec) -> State?, index: BandApps.Index, table: List<BandInstall.Slot?>?): List<Spec> =
        SPECS.filter { s -> stored(s) == null && installedVersion(s, index, table)?.let { versionAtLeast(it, s.since) } == true }

    /** Arms every spec [toArm] finds ([State.UNKNOWN]) and queues the one-time update pop-up for it. */
    fun arm(ctx: Context, index: BandApps.Index, table: List<BandInstall.Slot?>?) {
        val p = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        for (s in toArm({ state(ctx, it) }, index, table)) p.edit().putString("state.${s.key}", State.UNKNOWN.name).putBoolean("prompt.${s.app}", true).apply()
    }

    /** The app whose update pop-up is waiting, if any; it is cleared once shown. */
    fun pendingPrompt(ctx: Context): Spec? = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).let { p -> SPECS.firstOrNull { p.getBoolean("prompt.${it.app}", false) } }
    private fun pendingPrompt(ctx: Context, spec: Spec) = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean("prompt.${spec.app}", false)
    private fun takePrompt(ctx: Context, spec: Spec) = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().remove("prompt.${spec.app}").apply()

    /** What a migration notice asks the Storage tab to do: move the old files ([MIGRATE]) or delete them ([DELETE]). */
    enum class Action { MIGRATE, DELETE }
    /** Set by the activity: opens the Storage tab and starts the [Action] for the named app. */
    @Volatile var openMigrate: ((String, Action) -> Unit)? = null

    /**
     * After any complete or partial LIST of /user ([names]: its file names): [afterListing] for every armed app, so one listing settles all of them
     * (an app whose old files are gone stops showing the notice without its own Migrate tap).
     */
    fun settleAll(ctx: Context, names: Collection<String>, complete: Boolean) {
        for (s in SPECS) { val st = state(ctx, s) ?: continue; val next = afterListing(st, s.items(names).isNotEmpty(), complete); if (next != st) save(ctx, s, next) }
    }

    /** The update pop-up, once, over whatever screen calls it while visible; [app] limits it to that app's pop-up (an app's own tab). Later or a dismissal leaves the dot, the banner and the Storage tab's lines, which offer Migrate and Delete old data. */
    fun showPromptIfPending(act: android.app.Activity, app: String? = null) {
        val spec = (if (app == null) pendingPrompt(act) else spec(app)?.takeIf { pendingPrompt(act, it) }) ?: return
        takePrompt(act, spec)
        if (!showsNotice(state(act, spec))) return
        AppDialog.Builder(act).setTitle(act.getString(R.string.migrate_prompt_title, spec.app)).setMessage(act.getString(R.string.migrate_prompt_message, spec.app))
            .setPositiveButton(R.string.migrate_action) { _, _ -> openMigrate?.invoke(spec.app, Action.MIGRATE) }
            .setNeutralButton(R.string.migrate_delete) { _, _ -> openMigrate?.invoke(spec.app, Action.DELETE) }
            .setNegativeButton(R.string.migrate_later) { _, _ -> android.widget.Toast.makeText(act, act.getString(R.string.migrate_later_hint), android.widget.Toast.LENGTH_LONG).show() }.show()
    }

    /** The migration banner for [app] ([Banner]), hidden; [refresh] shows it at each viewing while the state is unsettled. */
    fun banner(act: android.app.Activity, ui: Ui, app: String, onDismiss: () -> Unit = {}): android.widget.LinearLayout =
        Banner.make(act, ui, act.getString(R.string.migrate_banner), listOf(
            act.getString(R.string.migrate_action) to { openMigrate?.invoke(app, Action.MIGRATE); Unit },
            act.getString(R.string.migrate_delete) to { openMigrate?.invoke(app, Action.DELETE); Unit }), onDismiss)
    fun refresh(ctx: Context, banner: android.view.View?, app: String) { banner?.visibility = if (notice(ctx, app)) android.view.View.VISIBLE else android.view.View.GONE }

    /**
     * For a tab that shows one app's band data and was built with [Ui.screen]: a [dot] beside its title and the [banner] on top of [col].
     * Returns what the tab calls each time it is shown (both refreshed, then the one-time update pop-up), as MusicTab.onShown does.
     */
    fun attach(act: android.app.Activity, ui: Ui, col: android.widget.LinearLayout, app: String): () -> Unit {
        val dot = dot(act, ui).apply { visibility = android.view.View.GONE; (layoutParams as android.widget.LinearLayout.LayoutParams).marginStart = ui.dp(10) }
        val title = col.getChildAt(1)      // Ui.screen: eyebrow, title, subtitle
        if (title is android.widget.TextView) {
            col.removeViewAt(1)
            col.addView(android.widget.LinearLayout(act).apply { orientation = android.widget.LinearLayout.HORIZONTAL; gravity = android.view.Gravity.CENTER_VERTICAL; addView(title); addView(dot) }, 1)
        }
        val banner = banner(act, ui, app)
        Banner.insert(ui, col, banner)
        return {
            refresh(act, banner, app)
            dot.visibility = if (notice(act, app)) android.view.View.VISIBLE else android.view.View.GONE
            showPromptIfPending(act, app)
        }
    }

    /** A small red dot (pending migration), for an app card or a page title. */
    fun dot(ctx: Context, ui: Ui): android.view.View = android.view.View(ctx).apply {
        background = android.graphics.drawable.GradientDrawable().apply { shape = android.graphics.drawable.GradientDrawable.OVAL; setColor(ui.color(R.color.danger_strong)) }
        layoutParams = android.widget.LinearLayout.LayoutParams(ui.dp(10), ui.dp(10))
        contentDescription = ctx.getString(R.string.migrate_dot)
    }

    /** Best effort, inside a band session the Music screen already opens: while the state is [State.UNKNOWN], the marker file means old data. */
    fun probeMarker(ctx: Context, spec: Spec, files: BandFiles) {
        if (state(ctx, spec) != State.UNKNOWN) return
        val present = runCatching { files.readPrefix(spec.marker, 1) != null }.getOrNull()
        val next = afterMarker(State.UNKNOWN, present)
        if (next != State.UNKNOWN) save(ctx, spec, next)
    }
}
