package dev.fit3.home

import android.Manifest
import dev.fit3.home.AppPermissions.Need
import org.junit.Assert.*
import org.junit.Test

class AppPermissionsTest {
    private val all = setOf(Manifest.permission.ACCESS_COARSE_LOCATION, Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_BACKGROUND_LOCATION,
        Manifest.permission.BLUETOOTH_CONNECT, Manifest.permission.POST_NOTIFICATIONS, Manifest.permission.READ_MEDIA_IMAGES, Manifest.permission.READ_EXTERNAL_STORAGE)
    private fun missing(sdk: Int, granted: Set<String>, battery: Boolean = true, listener: Boolean = true, restricted: Boolean = false) =
        AppPermissions.missing(sdk, { it in granted }, battery, listener, restricted)

    @Test fun nothingMissingWhenEverythingIsGranted() = assertEquals(emptyList<Need>(), missing(34, all))

    @Test fun backgroundLocationIsTheSilentOne() {
        assertEquals(listOf(Need.BACKGROUND), missing(34, all - Manifest.permission.ACCESS_BACKGROUND_LOCATION))
        assertEquals(emptyList<Need>(), missing(28, all - Manifest.permission.ACCESS_BACKGROUND_LOCATION))   // the permission does not exist before Android 10
    }

    @Test fun callPermissionsOnlyMatterWithCallerNamesOn() {
        fun calls(granted: Set<String>, on: Boolean) = AppPermissions.missing(34, { it in granted }, true, callNames = on)
        assertEquals(emptyList<Need>(), calls(all, false)); assertEquals(listOf(Need.CALLS), calls(all, true))
        assertEquals(listOf(Need.CALLS), calls(all + PhoneCalls.PERMISSIONS.take(2), true)); assertEquals(emptyList<Need>(), calls(all + PhoneCalls.PERMISSIONS, true))
    }

    @Test fun approximateLocationAloneCountsAsLocation() {
        assertEquals(listOf(Need.BACKGROUND), missing(34, all - Manifest.permission.ACCESS_FINE_LOCATION - Manifest.permission.ACCESS_BACKGROUND_LOCATION))
        assertTrue(Need.LOCATION in missing(34, emptySet()))
    }

    @Test fun versionGatedPermissions() {
        assertEquals(emptyList<Need>(), missing(30, setOf(Manifest.permission.ACCESS_COARSE_LOCATION, Manifest.permission.ACCESS_BACKGROUND_LOCATION, Manifest.permission.READ_EXTERNAL_STORAGE)))
        assertEquals(listOf(Need.NEARBY, Need.NOTIFICATIONS), missing(33, all - Manifest.permission.BLUETOOTH_CONNECT - Manifest.permission.POST_NOTIFICATIONS))
        assertEquals(listOf(Need.NEARBY), missing(31, all - Manifest.permission.BLUETOOTH_CONNECT - Manifest.permission.POST_NOTIFICATIONS))
    }

    @Test fun advisoryNeedsDoNotBlock() {
        val m = missing(34, all - Manifest.permission.POST_NOTIFICATIONS, battery = false)
        assertEquals(listOf(Need.NOTIFICATIONS, Need.BATTERY), m)
        assertTrue(m.none { it.blocking })
    }

    @Test fun requestsForegroundTogetherThenBackgroundAlone() {
        val m = missing(34, emptySet(), battery = false)
        assertEquals(listOf(Manifest.permission.ACCESS_COARSE_LOCATION, Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.BLUETOOTH_CONNECT, Manifest.permission.POST_NOTIFICATIONS),
            AppPermissions.nextRequest(m).toList())
        val afterForeground = missing(34, all - Manifest.permission.ACCESS_BACKGROUND_LOCATION, battery = false)
        assertEquals(listOf(Manifest.permission.ACCESS_BACKGROUND_LOCATION), AppPermissions.nextRequest(afterForeground).toList())
        assertEquals(0, AppPermissions.nextRequest(missing(34, all, battery = false)).size)
        assertEquals(0, AppPermissions.nextRequest(listOf(Need.BATTERY)).size)   // battery is a separate system screen
    }

    @Test fun switchedOffNotificationsDoNotStallTheChain() {
        // Granted but switched off in app settings: a POST_NOTIFICATIONS request would return at once, so it is left out and background location is next.
        val m = listOf(Need.BACKGROUND, Need.NOTIFICATIONS)
        assertEquals(listOf(Manifest.permission.ACCESS_BACKGROUND_LOCATION), AppPermissions.nextRequest(m, notificationsRequestable = false).toList())
        assertEquals(listOf(Manifest.permission.POST_NOTIFICATIONS), AppPermissions.nextRequest(m).toList())
    }

    @Test fun photoPermissionFollowsTheAndroidVersion() {
        assertEquals(listOf(Need.PHOTOS), missing(34, all - Manifest.permission.READ_MEDIA_IMAGES))
        assertEquals(emptyList<Need>(), missing(32, all - Manifest.permission.READ_MEDIA_IMAGES))       // storage permission before Android 13
        assertEquals(listOf(Need.PHOTOS), missing(32, all - Manifest.permission.READ_EXTERNAL_STORAGE))
    }

    @Test fun specialAccessesAreListedButNeverBlockGps() {
        val m = missing(34, all, battery = false, listener = false, restricted = true)
        assertEquals(listOf(Need.RESTRICTED, Need.NOTIFICATION_ACCESS, Need.BATTERY), m)
        assertTrue(m.none { it.blocking })
        assertEquals(emptyList<Need>(), missing(27, all, restricted = true))     // background restriction exists from Android 9
        assertFalse(Need.PHOTOS.gps || Need.NOTIFICATION_ACCESS.gps)
        assertEquals(0, AppPermissions.nextRequest(m).size)                     // settings screens, not runtime requests
    }
}
