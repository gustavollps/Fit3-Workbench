package dev.fit3.home

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** Storage seam so provisioning can be unit tested without Android Keystore. */
interface CloudStore {
    fun loadCloud(): CloudConfig?
    fun saveCloud(cloud: CloudConfig)
}

/**
 * Tuya cloud config is AES-GCM encrypted with a non-exportable Android Keystore key; command names and the
 * revision are plaintext.
 */
class SettingsStore(private val context: Context) : CloudStore {
    companion object {
        private const val ALIAS = "tuya-cloud"
        private val AAD = "fit3-tuya-cloud-v1".toByteArray(Charsets.UTF_8)
    }
    private val prefs = context.getSharedPreferences("settings", Context.MODE_PRIVATE)
    private fun key(): SecretKey {
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (store.getKey(ALIAS, null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").apply {
            init(KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT).setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).setKeySize(256).build())
        }.generateKey()
    }
    private fun newRevision() = java.util.UUID.randomUUID().toString()

    /** Stored command names (defaults when none are saved). Independent of the cloud config. */
    @Synchronized fun labels(): List<String> {
        return runCatching { prefs.getString("labels", null)!!.split(',').also { Settings.validateLabels(it) } }.getOrDefault(Settings.defaultLabels)
    }

    @Synchronized override fun loadCloud(): CloudConfig? = runCatching {
        val cipher = Cipher.getInstance("AES/GCM/NoPadding").apply {
            init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, Base64.decode(prefs.getString("cloud_iv", null)!!, Base64.NO_WRAP)))
            updateAAD(AAD)
        }
        CloudConfig.fromJson(String(cipher.doFinal(Base64.decode(prefs.getString("cloud", null)!!, Base64.NO_WRAP)), Charsets.UTF_8))
    }.getOrNull()

    @Synchronized override fun saveCloud(cloud: CloudConfig) {
        cloud.validate()
        TokenCache.shared.invalidate()
        val cipher = Cipher.getInstance("AES/GCM/NoPadding").apply { init(Cipher.ENCRYPT_MODE, key()); updateAAD(AAD) }
        val encrypted = cipher.doFinal(cloud.toJson().toByteArray(Charsets.UTF_8))
        WorkAdmission.cancel(context)
        check(prefs.edit().putString("revision", newRevision())
            .putString("cloud", Base64.encodeToString(encrypted, Base64.NO_WRAP))
            .putString("cloud_iv", Base64.encodeToString(cipher.iv, Base64.NO_WRAP)).commit())
    }

    @Synchronized fun saveLabels(labels: List<String>) {
        Settings.validateLabels(labels)
        WorkAdmission.cancel(context)
        check(prefs.edit().putString("revision", newRevision()).putString("labels", labels.joinToString(",")).commit())
    }

    /** Complete settings, or null when no valid cloud config is stored. */
    @Synchronized fun load(): Settings? {
        val cloud = loadCloud() ?: return null
        val labels = labels()
        var revision = prefs.getString("revision", null)
        if (revision.isNullOrEmpty()) { revision = newRevision(); prefs.edit().putString("revision", revision).commit() }
        return Settings(cloud, revision, labels)
    }
}
