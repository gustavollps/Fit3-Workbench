package dev.fit3.home

import android.Manifest
import android.animation.ObjectAnimator
import android.app.Activity
import android.view.View
import android.widget.LinearLayout

/**
 * The pop-up behind Settings > Permissions: one block per missing [AppPermissions.Need], a short explanation above its button. It rebuilds itself
 * after every system answer ([refresh]) and closes when nothing is missing. [flash] is the permission a notification asked for: its button blinks.
 */
class PermissionsDialog(private val act: Activity, private val ui: Ui, private val onChange: () -> Unit) {
    private var dialog: AppDialog? = null
    private var body: LinearLayout? = null
    private var flash: AppPermissions.Need? = null
    private var blink: ObjectAnimator? = null
    /** What the open pop-up shows: the once-a-second refresh rebuilds only when it changes (a rebuild restarts the blink and drops a tap in progress). */
    private var built: Pair<List<AppPermissions.Need>, AppPermissions.Need?>? = null

    val showing: Boolean get() = dialog?.isShowing == true

    fun show(flashNeed: AppPermissions.Need? = null) {
        flash = flashNeed
        built = null
        if (showing) { refresh(); return }   // already open: blink the new button, never a second pop-up
        val column = ui.column()
        body = column
        var shown: AppDialog? = null
        // The dismissal is delivered later: it must not clear a newer pop-up.
        shown = AppDialog.Builder(act).setTitle(R.string.perm_dialog_title).setView(column)
            .setNegativeButton(R.string.perm_close, null)
            .setOnDismissListener { if (dialog === shown) { blink?.cancel(); blink = null; dialog = null; body = null }; onChange() }.show()
        dialog = shown
        refresh()
    }

    /** Re-reads what is missing: grants drop out of the list, and the dialog closes once nothing is left. */
    fun refresh() {
        val column = body ?: return
        val missing = AppPermissions.missing(act)
        if (missing.isEmpty()) { dialog?.dismiss(); return }
        if (built == missing to flash) return
        built = missing to flash
        blink?.cancel(); blink = null
        column.removeAllViews()
        for (need in missing) {
            column.addView(ui.text(act.getString(titleOf(need)), 15f, bold = true).apply { setPadding(0, ui.dp(10), 0, 0) })
            column.addView(ui.muted(act.getString(whyOf(need))).apply { setPadding(0, ui.dp(2), 0, ui.dp(6)) })
            val button = ui.secondary(act.getString(R.string.perm_allow)) { request(need, missing) }
            column.addView(button, LinearLayout.LayoutParams(-1, ui.dp(48)))
            if (need == flash) blink = ObjectAnimator.ofFloat(button, View.ALPHA, 1f, 0.25f).apply {
                duration = 550; repeatCount = ObjectAnimator.INFINITE; repeatMode = ObjectAnimator.REVERSE; start()
            }
        }
    }

    private fun request(need: AppPermissions.Need, missing: List<AppPermissions.Need>) {
        when (need) {
            AppPermissions.Need.BATTERY -> AppPermissions.requestBatteryExemption(act)
            AppPermissions.Need.RESTRICTED -> AppPermissions.openAppSettings(act)
            AppPermissions.Need.NOTIFICATION_ACCESS -> AppPermissions.openNotificationAccess(act)
            AppPermissions.Need.PHOTOS -> act.requestPermissions(arrayOf(AppPermissions.photoPermission(android.os.Build.VERSION.SDK_INT)), 3)
            AppPermissions.Need.CALLS -> act.requestPermissions(PhoneCalls.PERMISSIONS.toTypedArray(), 3)
            // Granted but switched off in app settings (or Android 12 and older, where there is no runtime permission): only the settings page helps.
            AppPermissions.Need.NOTIFICATIONS -> if (AppPermissions.notificationsRequestable(act))
                act.requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 3) else AppPermissions.openAppSettings(act)
            // Android refuses "all the time" location until the foreground location is granted, so that one goes first.
            AppPermissions.Need.BACKGROUND -> act.requestPermissions(AppPermissions.nextRequest(missing.filter { it == AppPermissions.Need.LOCATION || it == need }, false), 3)
            else -> act.requestPermissions(AppPermissions.nextRequest(listOf(need)), 3)
        }
    }

    companion object {
        fun titleOf(n: AppPermissions.Need) = when (n) {
            AppPermissions.Need.LOCATION -> R.string.perm_title_location
            AppPermissions.Need.BACKGROUND -> R.string.perm_title_background
            AppPermissions.Need.NEARBY -> R.string.perm_title_nearby
            AppPermissions.Need.NOTIFICATIONS -> R.string.perm_title_notifications
            AppPermissions.Need.RESTRICTED -> R.string.perm_title_restricted
            AppPermissions.Need.PHOTOS -> R.string.perm_title_photos
            AppPermissions.Need.NOTIFICATION_ACCESS -> R.string.perm_title_notification_access
            AppPermissions.Need.CALLS -> R.string.perm_title_calls
            AppPermissions.Need.BATTERY -> R.string.perm_title_battery
        }
        fun whyOf(n: AppPermissions.Need) = when (n) {
            AppPermissions.Need.LOCATION -> R.string.perm_why_location
            AppPermissions.Need.BACKGROUND -> R.string.perm_why_background
            AppPermissions.Need.NEARBY -> R.string.perm_why_nearby
            AppPermissions.Need.NOTIFICATIONS -> R.string.perm_why_notifications
            AppPermissions.Need.RESTRICTED -> R.string.perm_why_restricted
            AppPermissions.Need.PHOTOS -> R.string.perm_why_photos
            AppPermissions.Need.NOTIFICATION_ACCESS -> R.string.perm_why_notification_access
            AppPermissions.Need.CALLS -> R.string.perm_why_calls
            AppPermissions.Need.BATTERY -> R.string.perm_why_battery
        }
    }
}
