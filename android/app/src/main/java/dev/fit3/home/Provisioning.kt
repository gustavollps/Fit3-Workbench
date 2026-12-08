package dev.fit3.home

import android.content.Context

/**
 * Import-once: a personal APK may bundle the private Tuya cloud config as an asset. On launch it is imported into
 * encrypted storage only when no valid cloud config is stored; a stored config is never overwritten. Later builds
 * ship without the asset and keep working from storage.
 */
object Provisioning {
    const val ASSET = "fit3_tuya_cloud.json"

    /** Returns true when the asset was imported. An absent asset is not an error; a malformed one throws. */
    fun importIfNeeded(store: CloudStore, readAsset: () -> String?): Boolean {
        if (store.loadCloud() != null) return false
        val text = readAsset() ?: return false
        store.saveCloud(CloudConfig.fromJson(text))
        return true
    }

    fun applyIfNeeded(context: Context): Boolean = importIfNeeded(SettingsStore(context)) {
        try { context.assets.open(ASSET).bufferedReader(Charsets.UTF_8).use { it.readText() } }
        catch (_: java.io.FileNotFoundException) { null }
    }
}
