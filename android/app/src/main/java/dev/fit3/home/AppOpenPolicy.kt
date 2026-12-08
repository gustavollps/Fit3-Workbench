package dev.fit3.home

import android.content.Context

/**
 * "Don't open the app if it is already running" (Settings, default on). scripts/band-install asks the companion (`BAND_STATUS --es app query`) before
 * it runs `am start`; the answer is [decide]. Nothing in the app itself starts an activity for a transmission (the GPS notifications only carry a
 * PendingIntent that opens the app when the user taps them). Kept in plain SharedPreferences so receivers and services read it with no UI.
 */
object AppOpenPolicy {
    private const val PREFS = "app-open"
    private const val KEY = "dont_open_if_running"
    /** True from MainActivity.onCreate to onDestroy: the app's task is alive (foreground or background). */
    @Volatile var activityAlive = false

    /** Pure: open the screen unless the setting is on and the activity is already alive. */
    fun shouldOpen(dontOpenIfRunning: Boolean, activityAlive: Boolean): Boolean = !(dontOpenIfRunning && activityAlive)

    fun dontOpenIfRunning(c: Context): Boolean = c.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getBoolean(KEY, true)
    fun setDontOpenIfRunning(c: Context, on: Boolean) { c.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putBoolean(KEY, on).apply() }
    fun decide(c: Context): Boolean = shouldOpen(dontOpenIfRunning(c), activityAlive)
}
