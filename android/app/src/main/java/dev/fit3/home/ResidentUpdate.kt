package dev.fit3.home

/** Prompt only after a verified write replaced the same resident app; new installs do not imply an old resident is active. */
internal object ResidentUpdate {
    private val files = setOf("music_app.f3x", "sets_timer.f3x", "map_app.f3x")
    fun needsRestart(file: String?, installedName: String?, replacedName: String?): Boolean =
        file in files && installedName != null && installedName == replacedName
}
