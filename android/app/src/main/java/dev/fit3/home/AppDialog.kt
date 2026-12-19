package dev.fit3.home

import android.app.Dialog
import android.content.Context
import android.content.DialogInterface
import android.os.Bundle
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/**
 * The app's own dialog, used in place of the system AlertDialog so every popup looks the same: a raised card, a bold title, the message split into
 * paragraphs (the first is the answer, the rest are quieter notes), and full-width buttons stacked under it. Actions are white, Cancel/Close is grey.
 * The builder mirrors the AlertDialog calls the app already makes, and [getButton] works as it does there (also before [show]).
 */
class AppDialog private constructor(ctx: Context, private val spec: Builder) : Dialog(ctx, R.style.AppDialogWindow) {
    companion object {
        const val BUTTON_POSITIVE = DialogInterface.BUTTON_POSITIVE
        const val BUTTON_NEGATIVE = DialogInterface.BUTTON_NEGATIVE
        const val BUTTON_NEUTRAL = DialogInterface.BUTTON_NEUTRAL
    }

    /** Failure dialogs colour the title. */
    enum class Tone { NORMAL, ERROR }

    private val ui = Ui(context)
    private val buttons = HashMap<Int, Button>()

    /** The button for [which] ([BUTTON_POSITIVE], [BUTTON_NEGATIVE], [BUTTON_NEUTRAL]); a detached stand-in when the dialog has none, so a caller never fails on it. */
    fun getButton(which: Int): Button = buttons[which] ?: Button(context)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setCancelable(spec.cancelable)
        val card = ui.column().apply {
            background = ui.rounded(ui.color(R.color.surface_raised), 22)
            setPadding(ui.dp(22), ui.dp(22), ui.dp(22), ui.dp(16))
        }
        spec.title?.let { card.addView(ui.text(it, 19f, if (spec.tone == Tone.ERROR) ui.color(R.color.danger) else ui.color(R.color.text), bold = true)) }
        spec.message?.let { addParagraphs(card, it) }
        spec.view?.let { v -> (v.parent as? ViewGroup)?.removeView(v); card.addView(v, LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(if (spec.title != null || spec.message != null) 14 else 0) }) }
        spec.items?.let { items -> items.forEachIndexed { i, label -> card.addView(itemRow(label, i)) } }
        if (spec.buttons.isNotEmpty()) {
            val bar = ui.column().apply { setPadding(0, ui.dp(10), 0, 0) }
            for (which in listOf(BUTTON_POSITIVE, BUTTON_NEUTRAL, BUTTON_NEGATIVE)) {
                val (label, listener) = spec.buttons[which] ?: continue
                val b = if (which == BUTTON_NEGATIVE) ui.secondary(label) {} else ui.primary(label) {}
                b.layoutParams = LinearLayout.LayoutParams(-1, ui.dp(48)).apply { topMargin = ui.dp(8) }
                b.setOnClickListener { listener?.onClick(this, which); dismiss() }
                buttons[which] = b; bar.addView(b)
            }
            card.addView(bar)
        }
        setContentView(ScrollView(context).apply { isFillViewport = false; addView(card, ViewGroup.LayoutParams(-1, -2)) })
        window?.apply {
            val width = if (spec.large) minOf((context.resources.displayMetrics.widthPixels * 0.96f).toInt(), ui.dp(640)) else minOf((context.resources.displayMetrics.widthPixels * 0.92f).toInt(), ui.dp(420))
            setLayout(width, WindowManager.LayoutParams.WRAP_CONTENT); setGravity(Gravity.CENTER)
            setDimAmount(0.6f); setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
        }
    }

    /** The first paragraph is the answer; later ones (after a blank line) are the quieter notes: what to do, what may have happened. */
    private fun addParagraphs(card: LinearLayout, message: CharSequence) {
        val parts = message.toString().split("\n\n")
        if (parts.size == 1 || message !is String) {
            card.addView(ui.text(message, 15f, ui.color(R.color.text)).apply { setPadding(0, ui.dp(10), 0, 0) }); return
        }
        parts.forEachIndexed { i, p ->
            val v = if (i == 0) ui.text(p.trim(), 15f, ui.color(R.color.text)) else ui.text(p.trim(), 13.5f, ui.color(R.color.text_secondary))
            v.setPadding(0, ui.dp(if (i == 0) 10 else 12), 0, 0); card.addView(v)
        }
    }

    private fun itemRow(label: CharSequence, index: Int): View {
        val choice = spec.checked >= 0
        val text = if (choice) (if (index == spec.checked) "●   " else "○   ") + label else label
        return ui.text(text, 16f).apply {
            background = ui.rounded(ui.color(R.color.border_strong), 16); setPadding(ui.dp(16), ui.dp(13), ui.dp(16), ui.dp(13))
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = ui.dp(8) }
            setOnClickListener { if (!choice) dismiss(); spec.itemListener?.onClick(this@AppDialog, index) }
        }
    }

    class Builder(private val ctx: Context) {
        internal var title: CharSequence? = null
        internal var message: CharSequence? = null
        internal var view: View? = null
        internal var items: Array<out CharSequence>? = null
        internal var checked = -1
        internal var itemListener: DialogInterface.OnClickListener? = null
        internal val buttons = HashMap<Int, Pair<CharSequence, DialogInterface.OnClickListener?>>()
        internal var cancelable = true
        internal var tone = Tone.NORMAL
        internal var large = false
        private var onDismiss: DialogInterface.OnDismissListener? = null

        fun setTitle(t: CharSequence?) = apply { title = t }
        fun setTitle(id: Int) = apply { title = ctx.getString(id) }
        fun setMessage(m: CharSequence?) = apply { message = m }
        fun setMessage(id: Int) = apply { message = ctx.getString(id) }
        fun setView(v: View?) = apply { view = v }
        fun setItems(options: Array<out CharSequence>, l: DialogInterface.OnClickListener) = apply { items = options; itemListener = l }
        fun setSingleChoiceItems(options: Array<out CharSequence>, selected: Int, l: DialogInterface.OnClickListener) = apply { items = options; checked = selected.coerceAtLeast(0); itemListener = l }
        fun setPositiveButton(t: CharSequence, l: DialogInterface.OnClickListener?) = apply { buttons[BUTTON_POSITIVE] = t to l }
        fun setPositiveButton(id: Int, l: DialogInterface.OnClickListener?) = setPositiveButton(ctx.getString(id), l)
        fun setNegativeButton(t: CharSequence, l: DialogInterface.OnClickListener?) = apply { buttons[BUTTON_NEGATIVE] = t to l }
        fun setNegativeButton(id: Int, l: DialogInterface.OnClickListener?) = setNegativeButton(ctx.getString(id), l)
        fun setNeutralButton(t: CharSequence, l: DialogInterface.OnClickListener?) = apply { buttons[BUTTON_NEUTRAL] = t to l }
        fun setNeutralButton(id: Int, l: DialogInterface.OnClickListener?) = setNeutralButton(ctx.getString(id), l)
        fun setCancelable(c: Boolean) = apply { cancelable = c }
        fun setOnDismissListener(l: DialogInterface.OnDismissListener?) = apply { onDismiss = l }
        /** A wider card for content that needs room (maps, previews); same look, scrim and stacking as every other dialog. */
        fun setLarge(l: Boolean) = apply { large = l }
        /** [Tone.ERROR] colours the title for a failure. */
        fun setTone(t: Tone) = apply { tone = t }

        /** The dialog with its buttons already built, so [AppDialog.getButton] works before [show]. */
        fun create(): AppDialog = AppDialog(ctx, this).also { d -> onDismiss?.let(d::setOnDismissListener); d.create() }
        fun show(): AppDialog = create().also { it.show() }
    }
}
