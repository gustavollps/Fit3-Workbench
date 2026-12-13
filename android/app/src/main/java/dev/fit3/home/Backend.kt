package dev.fit3.home

/** Each slot pairs a quick-reply label with a guarded Tuya scene. */
class Settings(val cloud: CloudConfig, val revision: String = "", val labels: List<String> = defaultLabels) {
    companion object {
        val defaultLabels = listOf("KITCHEN", "LIVING", "CLIMB", "PORCH", "POOL", "OFFICE", "BED", "ALL OFF")
        val commandLabels = defaultLabels + (9..24).map { "HOME %02d".format(java.util.Locale.US, it) }
        const val ALL_OFF_KEY = TuyaCloud.ALL_OFF
        val defaultSelectors = listOf("KITCHEN_LIGHTS", "LIVING_ROOM_LIGHTS", "BUG_TRAP", "PORCH_LIGHTS", "POOL_LIGHTS", "OFFICE_LIGHTS", "BEDROOM_LIGHTS")
        private val legacySelectors = listOf("KITCHEN_LIGHTS", "LIVING_ROOM_LIGHTS", "POOL_LIGHTS", "PORCH_LIGHTS", "BUG_TRAP", "BEDROOM_LIGHTS", "OFFICE_LIGHTS")
        /** Old "N RUN" order was kitchen, living, pool, porch, climb, bedroom, office. */
        private val legacyToCurrent = listOf(0, 1, 4, 3, 2, 6, 5)
        fun migrateSelectors(keys: List<String>): List<String> = if (keys.size == 5) keys + legacySelectors.drop(5) else keys
        /** Reorders seven selectors given in the old "N RUN" slot order into the current label order. */
        fun fromLegacyOrder(keys: List<String>): List<String> = migrateSelectors(keys).let { all -> legacyToCurrent.map { all[it] } }
        fun normalizeLabel(text: String) = text.trim().replace(Regex("\\s+"), " ").uppercase()
        /** Labels saved before ALL OFF existed have seven entries. */
        fun withAllOff(labels: List<String>) = if (labels.size == 7) labels + defaultLabels[7] else labels
        fun validateLabels(labels: List<String>) {
            require(labels.size == 8 && labels.all { it.length <= 12 && it.matches(Regex("[A-Z0-9]+( [A-Z0-9]+)*")) } && labels.toSet().size == 8) { "Enter eight different command names (A-Z, 0-9, single spaces, up to 12 characters)" }
        }
        fun key(slot: Int): String = when (slot) {
            in 1..7 -> defaultSelectors[slot - 1]
            8 -> ALL_OFF_KEY
            in 9..24 -> "HOME_%02d".format(java.util.Locale.US, slot)
            else -> throw IllegalArgumentException("Invalid control slot")
        }

        /**
         * Labels from settings saved by the old HTTPS-gateway app (plaintext "keys"/"labels" fields). Control keys are
         * now fixed, so when the old keys are a permutation of the fixed keys each name follows its old key; otherwise
         * names stay in slot order. Invalid names fall back to the defaults. URL/token are never carried over.
         */
        fun labelsFromGateway(keysField: String?, labelsField: String?): List<String> = runCatching {
            val legacy = labelsField == null
            val rawKeys = keysField?.split(',')
            val keys = if (rawKeys == null) defaultSelectors else if (legacy) fromLegacyOrder(rawKeys) else migrateSelectors(rawKeys)
            val labels = if (legacy) defaultLabels else withAllOff(labelsField!!.split(','))
            validateLabels(labels)
            val mapped = if (keys.size == 7 && keys.toSet() == defaultSelectors.toSet()) defaultSelectors.map { labels[keys.indexOf(it)] } + labels[7] else labels
            mapped.also { validateLabels(it) }
        }.getOrDefault(defaultLabels)
    }
    fun validate() { cloud.validate(); validateLabels(labels) }
    fun copy(cloud: CloudConfig = this.cloud, revision: String = this.revision, labels: List<String> = this.labels) = Settings(cloud, revision, labels)
    override fun equals(other: Any?) = other is Settings && cloud == other.cloud && revision == other.revision && labels == other.labels
    override fun hashCode() = listOf(cloud, revision, labels).hashCode()
    override fun toString() = "Settings(cloud=<redacted>, revision=$revision, labels=$labels)"
}

/** Direct Tuya cloud control. Contract with the app/watch: TRIGGER only, Reply(c, 255, ACCEPTED, source) or status 4 (timeout) / 3 (failure). */
class Backend(private val settings: Settings, private val cloudFactory: ((allOff: Boolean) -> TuyaCloud)? = null) {
    private fun cloud(allOff: Boolean): TuyaCloud = cloudFactory?.invoke(allOff)
        ?: TuyaCloud(settings.cloud, HttpsTuyaExchange(settings.cloud.host, if (allOff) 38000 else 10000))

    /** Read-only: fetches a token and checks the configured scene guards. Never triggers anything. */
    fun checkCloud(): List<CloudCheckItem> = try {
        settings.validate()
        cloud(true).check()
    } catch (_: java.net.SocketTimeoutException) {
        listOf(CloudCheckItem("CLOUD", false, "timed out"))
    } catch (_: Exception) {
        listOf(CloudCheckItem("CLOUD", false, "authentication or connection failed"))
    }

    fun execute(c: Command): Reply {
        Protocol.validate(c)
        // Desired-state SET/GET have no direct-cloud implementation; fail closed without any network call.
        if (c.type != Protocol.TRIGGER) return Reply(c, 255, 3)
        return try {
            settings.validate()
            cloud(false).trigger(Settings.key(c.device))
            Reply(c, 255, Protocol.ACCEPTED, "scene")
        } catch (_: java.net.SocketTimeoutException) { Reply(c, 255, 4) }
          catch (_: Exception) { Reply(c, 255, 3) }
    }
}
