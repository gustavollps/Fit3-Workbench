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
 * revision are plaintext. Settings from the old HTTPS-gateway app (url/token/keys/iv) are migrated once:
 * names are kept, the URL, bearer token and its Keystore key are deleted.
 */
class SettingsStore(private val context: Context) : CloudStore {
    companion object {
        private const val ALIAS = "tuya-cloud"
        private const val OLD_ALIAS = "backend-token"
        private val AAD = "fit3-tuya-cloud-v1".toByteArray(Charsets.UTF_8)
        val GATEWAY_FIELDS = listOf("url", "token", "iv", "keys")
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

    @Synchronized private fun migrateGateway() {
        val snapshot = prefs.all
        if (GATEWAY_FIELDS.none { snapshot.containsKey(it) }) return
        val labels = Settings.labelsFromGateway(snapshot["keys"] as? String, snapshot["labels"] as? String)
        WorkAdmission.cancel(context)
        val edit = prefs.edit()
        GATEWAY_FIELDS.forEach { edit.remove(it) }
        check(edit.putString("labels", labels.joinToString(",")).putString("revision", newRevision()).commit())
        runCatching { KeyStore.getInstance("AndroidKeyStore").apply { load(null) }.deleteEntry(OLD_ALIAS) }
    }

    /** Stored command names (defaults when none are saved). Independent of the cloud config. */
    @Synchronized fun labels(): List<String> {
        migrateGateway()
        return runCatching { Settings.withAllOff(prefs.getString("labels", null)!!.split(',')).also { Settings.validateLabels(it) } }.getOrDefault(Settings.defaultLabels)
    }

    @Synchronized override fun loadCloud(): CloudConfig? = runCatching {
        migrateGateway()
        val cipher = Cipher.getInstance("AES/GCM/NoPadding").apply {
            init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, Base64.decode(prefs.getString("cloud_iv", null)!!, Base64.NO_WRAP)))
            updateAAD(AAD)
        }
        CloudConfig.fromJson(String(cipher.doFinal(Base64.decode(prefs.getString("cloud", null)!!, Base64.NO_WRAP)), Charsets.UTF_8))
    }.getOrNull()

    @Synchronized override fun saveCloud(cloud: CloudConfig) {
        cloud.validate()
        TokenCache.shared.invalidate()
        migrateGateway()
        val cipher = Cipher.getInstance("AES/GCM/NoPadding").apply { init(Cipher.ENCRYPT_MODE, key()); updateAAD(AAD) }
        val encrypted = cipher.doFinal(cloud.toJson().toByteArray(Charsets.UTF_8))
        WorkAdmission.cancel(context)
        check(prefs.edit().putString("revision", newRevision())
            .putString("cloud", Base64.encodeToString(encrypted, Base64.NO_WRAP))
            .putString("cloud_iv", Base64.encodeToString(cipher.iv, Base64.NO_WRAP)).commit())
    }

    @Synchronized fun homeId(): String? {
        if (!prefs.contains("home_id")) return null
        val cipher = Cipher.getInstance("AES/GCM/NoPadding").apply {
            init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, Base64.decode(prefs.getString("home_id_iv", null)!!, Base64.NO_WRAP)))
            updateAAD(AAD)
        }
        return String(cipher.doFinal(Base64.decode(prefs.getString("home_id", null)!!, Base64.NO_WRAP)), Charsets.UTF_8)
    }

    @Synchronized fun saveHomeId(value: String) {
        require(value.isEmpty() || value.matches(Regex("[A-Za-z0-9_-]{1,128}")))
        val cipher = Cipher.getInstance("AES/GCM/NoPadding").apply { init(Cipher.ENCRYPT_MODE, key()); updateAAD(AAD) }
        val encrypted = cipher.doFinal(value.toByteArray(Charsets.UTF_8))
        check(prefs.edit().putString("home_id", Base64.encodeToString(encrypted, Base64.NO_WRAP))
            .putString("home_id_iv", Base64.encodeToString(cipher.iv, Base64.NO_WRAP)).commit())
    }

    @Synchronized fun saveLabels(labels: List<String>) {
        Settings.validateLabels(labels)
        migrateGateway()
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
