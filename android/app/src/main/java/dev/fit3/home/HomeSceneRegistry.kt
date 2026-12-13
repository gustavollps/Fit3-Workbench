package dev.fit3.home

import android.content.Context

/** The room/number of a command is independent of whether it is in the band layout. */
class HomeSceneRegistry(context: Context) {
    data class Entry(val command: Int, val icon: Int, val number: Int)
    private val app = context.applicationContext
    private val prefs = app.getSharedPreferences("home_scenes", Context.MODE_PRIVATE)
    private val layoutPrefs = app.getSharedPreferences("home_layout", Context.MODE_PRIVATE)

    companion object {
        val rooms = (0..14).toList()
        fun label(e: Entry): String = HomeLayoutModel.iconNames[e.icon] + if (e.number > 1) " ${e.number}" else ""
        private val commands = (1..24).filter { it != 8 }
        internal fun freeCommand(rows: List<Entry>, quarantined: Set<Int>, reserved: Set<Int>): Int? =
            commands.firstOrNull { id -> rows.none { it.command == id } && id !in quarantined && id !in reserved }

        /** Preserve every visible command/room pairing and the original fixed base commands. */
        fun initial(layout: List<HomeLayoutModel.Cell>, reserved: Set<Int> = emptySet()): List<Entry> {
            HomeLayoutModel.validate(layout)
            val result = mutableListOf(Entry(8, 7, 1))
            layout.filter { it != HomeLayoutModel.empty && it.command != 8 }.forEach { cell ->
                val number = (result.filter { it.icon == cell.icon }.maxOfOrNull { it.number } ?: 0) + 1
                result += Entry(cell.command, cell.icon, number)
            }
            val occupied = result.map { it.command }.toMutableSet()
            rooms.filter { icon -> result.none { it.icon == icon } }.forEach { icon ->
                val original = if (icon in 0..6) icon + 1 else 0
                val id = if (icon == HomeLayoutModel.GENERIC) 0 else if (original != 0 && original !in occupied) original else commands.firstOrNull { it !in occupied && it !in reserved } ?: 0
                if (id != 0) occupied.add(id)
                result += Entry(id, icon, 1)
            }
            return sorted(result)
        }
        internal fun includeAllOff(rows: List<Entry>): List<Entry> =
            sorted(if (rows.none { it.icon == 7 }) rows + Entry(8, 7, 1) else rows)
        private fun sorted(entries: List<Entry>) = entries.sortedWith(compareBy(Entry::icon, Entry::number))
    }

    private fun quarantine(): Set<Int> = prefs.getString("quarantine", "")!!.split(',').mapNotNull { it.toIntOrNull() }.toSet()
    private fun loadLayout() = HomeLayoutModel.loadString(layoutPrefs.getString("layout", null)) ?: HomeLayoutModel.default
    private fun save(rows: List<Entry>, quarantine: Set<Int> = quarantine(), edit: android.content.SharedPreferences.Editor = prefs.edit()) {
        require(rows.map { it.icon to it.number }.toSet().size == rows.size)
        val ids = rows.map { it.command }.filter { it != 0 }
        require(ids.toSet().size == ids.size && ids.none { it in quarantine })
        check(edit.putString("entries", sorted(rows).joinToString(";") { "${it.command},${it.icon},${it.number}" })
            .putString("quarantine", quarantine.sorted().joinToString(",")).commit())
    }
    @Synchronized fun entries(): List<Entry> {
        val text = prefs.getString("entries", null)
        if (text != null) {
            val rows = text.split(';').map { row -> row.split(',').map(String::toInt).let { Entry(it[0], it[1], it[2]) } }
            require(rows.all { it.icon in rooms && it.number >= 1 && (it.command == 0 || it.command in commands || it == Entry(8, 7, 1)) })
            return includeAllOff(if (rows.none { it.icon == HomeLayoutModel.GENERIC }) rows + Entry(0, HomeLayoutModel.GENERIC, 1) else rows)
        }
        return initial(loadLayout(), reservedCommands()).also { save(it) }
    }
    private fun reservedCommands(): Set<Int> {
        val cloud = SettingsStore(app).loadCloud()
        check(cloud != null || !app.getSharedPreferences("settings", Context.MODE_PRIVATE).contains("cloud")) {
            "Saved Tuya settings could not be read; scene assignments cannot be changed."
        }
        val keys = cloud?.scenes?.keys.orEmpty()
        return commands.filter { Settings.key(it) in keys }.toSet()
    }
    private fun genericValues(): Map<Int, HomeLayoutModel.Generic> = entries().filter { it.icon == HomeLayoutModel.GENERIC && it.command != 0 }.associate { e ->
        val p = "generic_${e.command}_"
        e.command to HomeLayoutModel.Generic(prefs.getInt(p + "off", 0), prefs.getString(p + "name", "Generic")!!,
            prefs.getString(p + "on", "On")!!, prefs.getString(p + "off_label", "Off")!!)
    }
    @Synchronized fun generic(): Map<Int, HomeLayoutModel.Generic> = genericValues()
    fun customName(command: Int): String? = prefs.getString("name_$command", null)?.takeIf { it.isNotEmpty() }
    fun names(): Map<Int, String> = entries().mapNotNull { e -> customName(e.command)?.let { e.command to it } }.toMap()
    fun display(e: Entry): String = genericValues()[e.command]?.name ?: customName(e.command) ?: label(e)
    @Synchronized fun renameScene(command: Int, name: String) {
        require(name.length <= 23 && name.all { it.code in 32..126 })
        check(prefs.edit().putString("name_$command", name).commit())
        check(layoutPrefs.edit().putBoolean("dirty", true).commit())
    }
    private fun nextId(rows: List<Entry>, extra: Set<Int> = emptySet()) = freeCommand(rows, quarantine(), reservedCommands() + genericValues().values.map { it.off }.toSet() + extra)
    private fun putGeneric(edit: android.content.SharedPreferences.Editor, command: Int, g: HomeLayoutModel.Generic): android.content.SharedPreferences.Editor {
        HomeLayoutModel.validateGeneric(g)
        val p = "generic_${command}_"
        return edit.putInt(p + "off", g.off).putString(p + "name", g.name).putString(p + "on", g.onLabel).putString(p + "off_label", g.offLabel)
    }
    @Synchronized fun rename(command: Int, name: String, on: String, off: String) {
        val old = requireNotNull(genericValues()[command]); val next = old.copy(name = name, onLabel = on, offLabel = off)
        check(putGeneric(prefs.edit(), command, next).commit())
        check(layoutPrefs.edit().putBoolean("dirty", true).commit())
    }
    private fun allocateGeneric(rows: List<Entry>, base: Entry): Entry? {
        val id = nextId(rows) ?: return null
        val off = nextId(rows, setOf(id)) ?: return null
        check(putGeneric(prefs.edit(), id, HomeLayoutModel.Generic(off, "Generic")).commit())
        val replacement = base.copy(command = id)
        save(rows.map { if (it == base) replacement else it })
        return replacement
    }
    @Synchronized fun ensureCommand(icon: Int): Entry? {
        val rows = entries(); val base = rows.firstOrNull { it.icon == icon && it.number == 1 } ?: return null
        if (base.command != 0) return base
        if (icon == HomeLayoutModel.GENERIC) return allocateGeneric(rows, base)
        val id = nextId(rows) ?: return null
        return base.copy(command = id).also { replacement -> save(rows.map { if (it == base) replacement else it }) }
    }
    @Synchronized fun add(icon: Int): Entry? {
        require(icon in rooms)
        val rows = entries(); val id = nextId(rows) ?: return null
        val off = if (icon == HomeLayoutModel.GENERIC) nextId(rows, setOf(id)) ?: return null else 0
        if (off != 0) check(putGeneric(prefs.edit(), id, HomeLayoutModel.Generic(off, "Generic")).commit())
        val number = (rows.filter { it.icon == icon }.maxOfOrNull { it.number } ?: 0) + 1
        return Entry(id, icon, number).also { save(rows + it) }
    }
    @Synchronized fun forButton(icon: Int, layout: List<HomeLayoutModel.Cell>): Entry? {
        val used = layout.map { it.command }.toSet()
        val available = entries().firstOrNull { it.icon == icon && (it.command == 0 || it.command !in used) }
        return if (available?.command == 0) ensureCommand(icon) else available ?: add(icon)
    }
    /** Clear the old command before making it unavailable; retain its ID until the band layout is saved. */
    @Synchronized fun remove(command: Int): Boolean {
        val rows = entries(); val e = rows.firstOrNull { it.command == command && it.number > 1 } ?: return false
        val generic = genericValues()[command]
        val store = SettingsStore(app)
        val cloud = store.loadCloud()
        check(cloud != null || !app.getSharedPreferences("settings", Context.MODE_PRIVATE).contains("cloud")) {
            "Saved Tuya settings could not be read; scene assignments cannot be changed."
        }
        cloud?.let {
            val key = Settings.key(command)
            val keys = setOfNotNull(key, generic?.off?.let(Settings::key))
            if (keys.any { k -> k in it.scenes }) store.saveCloud(CloudConfig(it.region, it.accessId, it.accessSecret, it.scenes - keys))
        }
        check(prefs.edit().remove("name_$command").commit())
        save(rows - e, quarantine() + command + listOfNotNull(generic?.off))
        val old = loadLayout(); val retained = old.filter { it != HomeLayoutModel.empty && it.command != command }
        if (retained.size != old.count { it != HomeLayoutModel.empty }) {
            val next = retained + List(HomeLayoutModel.COUNT - retained.size) { HomeLayoutModel.empty }
            check(layoutPrefs.edit().putString("layout", HomeLayoutModel.saveString(next)).putBoolean("dirty", true).commit())
        }
        return true
    }
    /** Import does not silently rebind an already known command to another room. */
    @Synchronized fun reconcile(layout: List<HomeLayoutModel.Cell>, generic: Map<Int, HomeLayoutModel.Generic> = emptyMap(), names: Map<Int, String> = emptyMap()) {
        HomeLayoutModel.validate(layout)
        var rows = entries()
        val previousGeneric = genericValues()
        val reserved = reservedCommands()
        val edit = prefs.edit()
        layout.filter { it != HomeLayoutModel.empty }.forEach { cell ->
            require(cell.command !in quarantine()) { "The band contains a deleted scene. Save the current buttons to the band first." }
            val existing = rows.firstOrNull { it.command == cell.command }
            require(existing == null || existing.icon == cell.icon) { "The band has a different room for a scene. Save the current buttons to the band first." }
            require(previousGeneric.values.none { it.off == cell.command }) { "The band command conflicts with a generic action." }
            if (cell.icon == HomeLayoutModel.GENERIC) {
                val incoming = requireNotNull(generic[cell.command]) { "Generic device details are missing" }
                val prior = previousGeneric[cell.command]
                require(prior == null || prior.off == incoming.off) { "The band has a different action for a generic device. Save the current buttons to the band first." }
                require(rows.none { it.command == incoming.off } && previousGeneric.none { it.key != cell.command && it.value.off == incoming.off } && incoming.off !in quarantine()) { "The band has a conflicting generic action." }
                require(prior != null || (incoming.off !in reserved && (existing != null || cell.command !in reserved))) { "The band action conflicts with a configured scene." }
                putGeneric(edit, cell.command, incoming)
            } else edit.putString("name_${cell.command}", names[cell.command])
            if (existing == null) {
                val base = rows.firstOrNull { it.icon == cell.icon && it.number == 1 && it.command == 0 }
                rows = if (base != null) rows.map { if (it == base) it.copy(command = cell.command) else it }
                else rows + Entry(cell.command, cell.icon, (rows.filter { it.icon == cell.icon }.maxOfOrNull { it.number } ?: 0) + 1)
            }
        }
        save(rows, quarantine(), edit)
    }
    @Synchronized fun bandSaved(layout: List<HomeLayoutModel.Cell>) {
        val onBand = layout.map { it.command }.toSet()
        save(entries(), quarantine().filter { it in onBand }.toSet())
    }
}
