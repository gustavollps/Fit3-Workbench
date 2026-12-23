package dev.fit3.home

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.os.PowerManager

/**
 * Everything the app needs from the user, as one checklist: Settings > Permissions lists all of it, the Map page's GPS card only the [Need.gps]
 * ones, and the band hears about the GPS-blocking ones through [dev.fit3.home.map.GpsStatus.Reason.PERMISSIONS]. A feature that finds one
 * missing asks through [PermissionPrompt].
 *
 * [Need.BACKGROUND] matters because the band asks for GPS while the companion is not on screen: a foreground service started that way keeps only
 * "while in use" location access, which Android withholds silently (granted permission, enabled provider, no callbacks). Unverified on a device
 * (docs/status.md); the checklist asks for it so the band-triggered start works either way.
 */
object AppPermissions {
    /** [blocking]: a band-started GPS feed cannot work without it. [gps]: shown in the Map page's GPS checklist. Order = display order. */
    enum class Need(val blocking: Boolean, val gps: Boolean) {
        /** Approximate or precise location. */
        LOCATION(true, true),
        /** "Allow all the time" (Android 10+); lets a band-started feed receive location without the app on screen. */
        BACKGROUND(true, true),
        /** Nearby devices (Android 12+): the band link itself. */
        NEARBY(true, true),
        /** Android 13+: the link notification the band replies to is hidden without it, so no band command reaches the phone. The feed itself still runs. */
        NOTIFICATIONS(false, true),
        /** Battery "Restricted" (Android 9+ background restriction): background starts and running work may be stopped. Inference, unverified (docs/status.md). */
        RESTRICTED(false, true),
        /** Read the camera pictures (READ_MEDIA_IMAGES on Android 13+, storage before): the band's Photo app. */
        PHOTOS(false, false),
        /** Notification access for [WhatsAppPhotos]: the band's WhatsApp photo view and the caller name ([CallNameLink], [CallNotice]). */
        NOTIFICATION_ACCESS(false, false),
        /** Phone state, call log and contacts ([PhoneCalls.PERMISSIONS]): the caller name of normal calls. Listed only while a caller-name switch is on. */
        CALLS(false, false),
        /** Not exempt from battery optimisation. Optional: the foreground feed and notification-reply starts work without it; Doze may slow it. */
        BATTERY(false, true)
    }

    /** Pure core. [granted] answers a runtime permission name; the special accesses come as booleans. */
    fun missing(sdk: Int, granted: (String) -> Boolean, batteryExempt: Boolean, listenerEnabled: Boolean = true, backgroundRestricted: Boolean = false, callNames: Boolean = false): List<Need> {
        val out = ArrayList<Need>()
        val location = granted(Manifest.permission.ACCESS_COARSE_LOCATION) || granted(Manifest.permission.ACCESS_FINE_LOCATION)
        if (!location) out += Need.LOCATION
        if (sdk >= 29 && !granted(Manifest.permission.ACCESS_BACKGROUND_LOCATION)) out += Need.BACKGROUND
        if (sdk >= 31 && !granted(Manifest.permission.BLUETOOTH_CONNECT)) out += Need.NEARBY
        if (sdk >= 33 && !granted(Manifest.permission.POST_NOTIFICATIONS)) out += Need.NOTIFICATIONS
        if (sdk >= 28 && backgroundRestricted) out += Need.RESTRICTED
        if (!granted(photoPermission(sdk))) out += Need.PHOTOS
        if (!listenerEnabled) out += Need.NOTIFICATION_ACCESS
        if (callNames && !PhoneCalls.PERMISSIONS.all(granted)) out += Need.CALLS
        if (!batteryExempt) out += Need.BATTERY
        return out
    }

    fun photoPermission(sdk: Int): String = if (sdk >= 33) Manifest.permission.READ_MEDIA_IMAGES else Manifest.permission.READ_EXTERNAL_STORAGE

    fun missing(context: Context): List<Need> {
        val pm = context.getSystemService(PowerManager::class.java)
        val exempt = runCatching { pm.isIgnoringBatteryOptimizations(context.packageName) }.getOrDefault(true)
        val sdk = android.os.Build.VERSION.SDK_INT
        val restricted = sdk >= 28 && runCatching { context.getSystemService(android.app.ActivityManager::class.java).isBackgroundRestricted }.getOrDefault(false)
        // Notifications switched off in the app's settings count too (POST_NOTIFICATIONS is only the Android 13+ runtime half of it).
        val notifications = runCatching { context.getSystemService(android.app.NotificationManager::class.java).areNotificationsEnabled() }.getOrDefault(true)
        return missing(sdk, { context.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED && (it != Manifest.permission.POST_NOTIFICATIONS || notifications) },
            exempt, runCatching { WhatsAppPhotos.enabled(context) }.getOrDefault(true), restricted, PhoneCalls.wanted(context))
            .let { if (!notifications && Need.NOTIFICATIONS !in it) (it + Need.NOTIFICATIONS).sortedBy { n -> n.ordinal } else it }
    }

    /** The Map page's checklist. */
    fun missingForGps(context: Context): List<Need> = missing(context).filter { it.gps }

    /** True while something that stops a band-started feed is missing (the advisory ones do not count). */
    fun blocked(context: Context): Boolean = missing(context).any { it.blocking }
    fun blockedOtherThanLocation(context: Context): Boolean = missing(context).any { it.blocking && it != Need.LOCATION }

    /**
     * The next runtime request of the GPS chain: the foreground permissions together, and only once they are granted the background one (Android 11+
     * refuses to combine them and opens the system's location settings for it). Empty when only settings screens ([Need.BATTERY], [Need.RESTRICTED]) or nothing is left.
     */
    fun nextRequest(missing: List<Need>, notificationsRequestable: Boolean = true): Array<String> {
        val first = ArrayList<String>()
        if (Need.LOCATION in missing) { first += Manifest.permission.ACCESS_COARSE_LOCATION; first += Manifest.permission.ACCESS_FINE_LOCATION }
        if (Need.NEARBY in missing) first += Manifest.permission.BLUETOOTH_CONNECT
        if (Need.NOTIFICATIONS in missing && notificationsRequestable) first += Manifest.permission.POST_NOTIFICATIONS
        if (first.isNotEmpty()) return first.toTypedArray()
        return if (Need.BACKGROUND in missing) arrayOf(Manifest.permission.ACCESS_BACKGROUND_LOCATION) else emptyArray()
    }

    /**
     * Whether [Need.NOTIFICATIONS] can be fixed by a runtime request: only Android 13+ with the permission not granted. Otherwise (granted but
     * switched off in the app's settings, or Android 12 and older) a request returns at once without a dialog, and only [openAppSettings] helps.
     */
    fun notificationsRequestable(context: Context): Boolean =
        android.os.Build.VERSION.SDK_INT >= 33 && context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED

    /** The system's "do not restrict this app's battery" prompt (falls back to the battery settings list). */
    fun requestBatteryExemption(act: android.app.Activity) {
        val direct = android.content.Intent(android.provider.Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, android.net.Uri.parse("package:${act.packageName}"))
        runCatching { act.startActivity(direct) }.onFailure { runCatching { act.startActivity(android.content.Intent(android.provider.Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS)) } }
    }

    /** "Restricted" is lifted on the app's own settings page (Battery). Notifications switched off in app settings, too. */
    fun openAppSettings(act: android.app.Activity) {
        runCatching { act.startActivity(android.content.Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS, android.net.Uri.parse("package:${act.packageName}"))) }
    }

    /** The system list where Fit 3's notification listener is switched on (the detail page directly on Android 11+). */
    fun openNotificationAccess(act: android.app.Activity) {
        val component = android.content.ComponentName(act, WhatsAppPhotos::class.java).flattenToString()
        val detail = if (android.os.Build.VERSION.SDK_INT >= 30) android.content.Intent(android.provider.Settings.ACTION_NOTIFICATION_LISTENER_DETAIL_SETTINGS)
            .putExtra(android.provider.Settings.EXTRA_NOTIFICATION_LISTENER_COMPONENT_NAME, component) else null
        runCatching { act.startActivity(detail ?: error("old")) }.onFailure { runCatching { act.startActivity(android.content.Intent(android.provider.Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS)) } }
    }
}
