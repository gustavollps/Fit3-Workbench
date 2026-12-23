package dev.fit3.home

import android.app.Activity
import android.view.View
import android.widget.LinearLayout

/**
 * The dismissable top banner of a screen (Storage tab "open the Storage app" reminder, the data-migration notice): one look for every banner.
 * [make] builds it hidden; [insert] puts it first in a screen column. Dismiss hides it for the current viewing only; the caller decides when it shows again.
 */
object Banner {
    /** [actions]: extra buttons placed before Dismiss (label, click); with any, the buttons go on their own row below the full-width text (beside it, they left the text a few characters wide). [onDismiss]: told when Dismiss hides it (a screen that rebuilds its views remembers it for the viewing). */
    fun make(act: Activity, ui: Ui, text: String, actions: List<Pair<String, () -> Unit>> = emptyList(), onDismiss: () -> Unit = {}): LinearLayout {
        val banner = LinearLayout(act)
        val label = ui.text(text, 14f).apply { setPadding(0, 0, ui.dp(12), 0) }
        fun button(text: String, onClick: () -> Unit) = ui.secondary(text, onClick).apply { minHeight = ui.dp(40); minimumHeight = ui.dp(40) }
        return banner.apply {
            setBackgroundResource(R.drawable.bg_banner); setPadding(ui.dp(14), ui.dp(10), ui.dp(10), ui.dp(10)); visibility = View.GONE
            val dismiss = button(act.getString(R.string.storage_banner_dismiss)) { banner.visibility = View.GONE; onDismiss() }
            if (actions.isEmpty()) {
                orientation = LinearLayout.HORIZONTAL; gravity = android.view.Gravity.CENTER_VERTICAL
                addView(label, LinearLayout.LayoutParams(0, -2, 1f)); addView(dismiss, LinearLayout.LayoutParams(-2, -2))
            } else {
                orientation = LinearLayout.VERTICAL
                val buttons = actions.map { (t, click) -> button(t, click) } + dismiss
                buttons.forEach { it.textSize = 14f; it.setPadding(ui.dp(13), 0, ui.dp(13), 0) }   // three fit one line on most phones; the row wraps when they do not
                addView(label, LinearLayout.LayoutParams(-1, -2)); addView(ui.row(*buttons.toTypedArray(), gravity = android.view.Gravity.START))
            }
        }
    }

    fun insert(ui: Ui, col: LinearLayout, banner: View) = col.addView(banner, 0, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = ui.dp(14) })
}
