package dev.fit3.home

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import dev.fit3.home.map.RoutingProvider
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** The routing choice is private app data; the API key is encrypted with Android Keystore. */
class RouteSettings(context: Context) {
    private val prefs = context.getSharedPreferences("route_settings", Context.MODE_PRIVATE)
    var provider: RoutingProvider
        get() = runCatching { RoutingProvider.valueOf(prefs.getString("provider", "GOOGLE")!!) }.getOrDefault(RoutingProvider.GOOGLE)
        set(value) { check(prefs.edit().putString("provider", value.name).commit()) }

    private fun key(): SecretKey {
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (store.getKey("google-routes", null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").apply {
            init(KeyGenParameterSpec.Builder("google-routes", KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).setKeySize(256).build())
        }.generateKey()
    }
    fun routesKey(): String {
        if (!prefs.contains("key")) return BuildConfig.GOOGLE_ROUTES_KEY
        return try {
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, Base64.decode(prefs.getString("iv", ""), Base64.NO_WRAP)))
            String(cipher.doFinal(Base64.decode(prefs.getString("key", ""), Base64.NO_WRAP)), Charsets.UTF_8)
        } catch (e: Exception) { throw IllegalStateException("Could not read the saved Google Routes key. Save it again.", e) }
    }
    fun saveKey(value: String) {
        val cipher = Cipher.getInstance("AES/GCM/NoPadding").apply { init(Cipher.ENCRYPT_MODE, key()) }
        val encrypted = cipher.doFinal(value.trim().toByteArray(Charsets.UTF_8))
        check(prefs.edit().putString("key", Base64.encodeToString(encrypted, Base64.NO_WRAP))
            .putString("iv", Base64.encodeToString(cipher.iv, Base64.NO_WRAP)).commit())
    }
}
