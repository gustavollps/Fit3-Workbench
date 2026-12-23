package dev.fit3.home

/** What the phone keeps of the band's storage readings (the Storage tab's bars, band-app data checks, the firmware upload guard). */
object BandStorageStore {
    private const val PREFS = "bandstorage"
    fun load(ctx: android.content.Context): Pair<BandStorage.Report, Long>? = runCatching {
        val p = ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE)
        BandStorage.fromJson(p.getString("report", null))?.let { it to p.getLong("at", 0) }
    }.getOrNull()
    fun save(ctx: android.content.Context, report: BandStorage.Report, at: Long) {
        ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE).edit().putString("report", BandStorage.toJson(report)).putLong("at", at).apply()
    }
    /** The latest figures-only reading (the Space probe file alone), by a folder read in the Storage tab or a Music send. */
    fun saveSpace(ctx: android.content.Context, m: BandSpace.Measure, at: Long) {
        val j = org.json.JSONObject().put("part", m.part).put("at", at)
        m.user?.let { j.put("user", org.json.JSONArray().put(it.free).put(it.total)) }; m.nand?.let { j.put("nand", org.json.JSONArray().put(it.free).put(it.total)) }
        ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE).edit().putString("space", j.toString()).apply()
    }
    fun loadSpace(ctx: android.content.Context): Pair<BandSpace.Measure, Long>? = runCatching {
        val j = org.json.JSONObject(ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE).getString("space", null) ?: return null)
        fun dev(a: org.json.JSONArray?) = a?.let { BandSpace.Device(it.getLong(0), it.getLong(1)) }
        BandSpace.Measure(j.getInt("part"), dev(j.optJSONArray("user")), dev(j.optJSONArray("nand"))) to j.getLong("at")
    }.getOrNull()
    /** The newest storage figures from either a full check or a quick reading. */
    fun latestSpace(ctx: android.content.Context): Pair<BandSpace.Measure, Long>? =
        listOfNotNull(load(ctx)?.let { (r, at) -> r.space?.let { it to at } }, loadSpace(ctx)).maxByOrNull { it.second }
    fun saveApp(ctx: android.content.Context, name: String, report: BandStorage.Report, at: Long) {
        ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE).edit().putString("app:$name", BandStorage.toJson(report)).putLong("app-at:$name", at).apply()
    }
    fun loadApp(ctx: android.content.Context, name: String): Pair<BandStorage.Report, Long>? = runCatching {
        val p = ctx.getSharedPreferences(PREFS, android.content.Context.MODE_PRIVATE)
        BandStorage.fromJson(p.getString("app:$name", null))?.let { it to p.getLong("app-at:$name", 0) }
    }.getOrNull()
}
