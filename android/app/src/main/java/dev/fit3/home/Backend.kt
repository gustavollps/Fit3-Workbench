package dev.fit3.home

/** Slot i (1..7) pairs quick-reply label i with fixed control key i; every slot is a guarded Tuya toggle scene.
 *  Slot 8 (last label, default "ALL OFF") turns off every light the cloud reports as on. */
class Settings(val cloud: CloudConfig, val revision: String = "", val labels: List<String> = defaultLabels) {
    companion object {
        val defaultLabels = listOf("KITCHEN", "LIVING", "CLIMB", "PORCH", "POOL", "OFFICE", "BED", "ALL OFF")
        val commandLabels = defaultLabels + (9..24).map { "HOME %02d".format(java.util.Locale.US, it) }
        const val ALL_OFF_KEY = TuyaCloud.ALL_OFF
        val defaultSelectors = listOf("KITCHEN_LIGHTS", "LIVING_ROOM_LIGHTS", "BUG_TRAP", "PORCH_LIGHTS", "POOL_LIGHTS", "OFFICE_LIGHTS", "BEDROOM_LIGHTS")
        fun normalizeLabel(text: String) = text.trim().replace(Regex("\\s+"), " ").uppercase()
        fun validateLabels(labels: List<String>) {
            require(labels.size == 8 && labels.all { it.length <= 12 && it.matches(Regex("[A-Z0-9]+( [A-Z0-9]+)*")) } && labels.toSet().size == 8) { "Enter eight different command names (A-Z, 0-9, single spaces, up to 12 characters)" }
        }
        fun key(slot: Int): String = when (slot) {
            in 1..7 -> defaultSelectors[slot - 1]
            8 -> ALL_OFF_KEY
            in 9..24 -> "HOME_%02d".format(java.util.Locale.US, slot)
            else -> throw IllegalArgumentException("Invalid control slot")
        }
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

    /** Read-only: fetches a token and checks the seven scene guards. Never triggers anything. */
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
        val allOff = c.device == 8
        val source = if (allOff) "all_off" else "scene"
        return try {
            settings.validate()
            cloud(allOff).trigger(Settings.key(c.device))
            Reply(c, 255, Protocol.ACCEPTED, source)
        } catch (_: java.net.SocketTimeoutException) { Reply(c, 255, 4) }
          catch (_: Exception) { Reply(c, 255, 3) }
    }
}
