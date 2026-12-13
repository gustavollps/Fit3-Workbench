package dev.fit3.home

/** Saves only changed, valid drafts. Scene selections use the same encrypted store as credentials. */
internal class HomeSettingsPersistence(
    private val store: CloudStore,
    initialCloud: CloudConfig?,
    initialHome: String,
    private val initialDraft: CloudConfig?,
    private val saveHome: (String) -> Unit,
) {
    private var cloud = initialCloud
    private var home = initialHome

    fun save(draft: CloudConfig, homeId: String): Boolean {
        if ((draft == cloud || (cloud == null && draft == initialDraft)) && homeId == home) return true
        if (homeId.isNotEmpty() && !homeId.matches(Regex("[A-Za-z0-9_-]{1,128}"))) return false
        return try {
            if (draft != cloud) { store.saveCloud(draft); cloud = draft }
            if (homeId != home) { saveHome(homeId); home = homeId }
            true
        } catch (_: Exception) { false }
    }
}

/** All Home-settings exit paths must persist before the view is removed. */
internal fun leaveHomeSettings(save: () -> Boolean, remove: () -> Unit): Boolean {
    if (!save()) return false
    remove()
    return true
}
