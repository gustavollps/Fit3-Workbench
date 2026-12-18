package dev.fit3.home

import android.content.Context
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.text.InputType
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.*

/** Small view factory for the companion's screens: black backgrounds, dark panels and pill buttons. */
class Ui(val ctx: Context) {
    fun dp(v: Int) = (v * ctx.resources.displayMetrics.density).toInt()
    fun color(id: Int) = ctx.getColor(id)
    private fun attr(id: Int): Int { val t = TypedValue(); ctx.theme.resolveAttribute(id, t, true); return t.data }
    val accentText get() = attr(R.attr.accentTextColor)
    val onAccent get() = attr(R.attr.onAccentColor)
    val accent get() = attr(R.attr.accentColor)
    /** The prototype's .statusline colour. */
    val statusColor = 0xFFB8CEEF.toInt()

    fun text(text: CharSequence, sp: Float = 16f, color: Int = color(R.color.text), bold: Boolean = false) = TextView(ctx).apply {
        this.text = text; textSize = sp; setTextColor(color); if (bold) setTypeface(typeface, Typeface.BOLD); setLineSpacing(0f, 1.1f)
    }
    fun body(text: CharSequence) = text(text, 14f, color(R.color.text_secondary))
    fun muted(text: CharSequence) = text(text, 13f, color(R.color.text_secondary))
    /** One short result line under a panel (prototype .statusline); hidden while empty. */
    fun status() = text("", 13f, statusColor).apply { setPadding(0, dp(10), 0, 0); visibility = View.GONE }
    fun setStatus(view: TextView, text: CharSequence, error: Boolean = false) {
        view.text = text; view.setTextColor(if (error) color(R.color.danger) else statusColor); view.visibility = if (text.isEmpty()) View.GONE else View.VISIBLE
    }
    /** A short result that does not belong to one panel line: shown briefly, longer for a failure so it can be read. Main thread. */
    fun toast(text: CharSequence, error: Boolean = false) {
        if (text.isNotEmpty()) android.widget.Toast.makeText(ctx, text, if (error || text.length > 40) android.widget.Toast.LENGTH_LONG else android.widget.Toast.LENGTH_SHORT).show()
    }

    /** A failure or an unconfirmed result that needs reading, not a toast: [title] names the action, [message] says what happened and what to do. Main thread. */
    fun failureDialog(title: String, message: String) {
        showFailure(title, message)
    }

    /**
     * A failed band read or write for [what] ("tiles"). The user sees a generic line, plus one sentence only when they can act on it: a known link cause
     * (Bluetooth off, band busy, out of reach...) or, after a failed save, that the band's copy is unknown. The error itself goes to the log, not the screen. Main thread.
     */
    /**
     * A failed read or save. [retry] repeats the same action; for a save, [readFromBand] fetches the band's copy first (its file may be incomplete); for a
     * damaged file, [overwrite] replaces it with what the app currently holds. Each button appears only when its callback is given.
     */
    fun failureDialog(title: String, what: String, e: Throwable, write: Boolean, retry: (() -> Unit)? = null, readFromBand: (() -> Unit)? = null, overwrite: (() -> Unit)? = null) {
        android.util.Log.w("BandFailure", "$what ${if (write) "save" else "read"} failed: ${e.javaClass.simpleName}: ${e.message}", e)
        val known = (e as? LinkException)?.kind?.takeIf { it != SyncError.BAND_ERROR && it != SyncError.DENIED }
        val cause = known?.let { ctx.resources.getIdentifier("err_${it.name}", "string", ctx.packageName).takeIf { id -> id != 0 }?.let(ctx::getString) }
        val damaged = e is DamagedBandFile
        val message = when {
            damaged -> "The $what file on the band is damaged and cannot be read.\n\nOverwrite it with the $what shown here, or try reading it again."
            cause != null -> cause
            write -> "Something went wrong while saving the $what. Try again.\n\nRead from the band before saving again: its copy may be incomplete."
            else -> "Something went wrong while reading the $what. Try again."
        }
        val b = AppDialog.Builder(ctx).setTitle(title).setMessage(message).setTone(AppDialog.Tone.ERROR)
        retry?.let { b.setPositiveButton("Try again") { _, _ -> it() } }
        if (damaged && overwrite != null) b.setNeutralButton("Overwrite band with current $what") { _, _ -> overwrite() }
        else if (write && readFromBand != null) b.setNeutralButton("Read from band") { _, _ -> readFromBand() }
        b.setNegativeButton(if (retry == null) "OK" else "Close", null).show()
    }
    private fun showFailure(title: String, message: String) {
        AppDialog.Builder(ctx).setTitle(title).setMessage(message).setNegativeButton("OK", null).show()
    }

    // ---- Band command feedback: coloured result line plus a glowing outline on the button that sent it ----
    enum class Outcome { PENDING, OK, FAIL }
    private class Glow(val drawable: GlowDrawable, val hide: Runnable, var anim: android.animation.ValueAnimator? = null)
    private val glows = java.util.WeakHashMap<View, Glow>()
    private val handler = android.os.Handler(android.os.Looper.getMainLooper())

    private inner class GlowDrawable(val color: Int, val pad: Int, val radius: Float) : android.graphics.drawable.Drawable() {
        private val paint = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply { style = android.graphics.Paint.Style.STROKE }
        private var a = 255
        override fun draw(c: android.graphics.Canvas) {
            val b = bounds; val d = ctx.resources.displayMetrics.density
            // Soft halo: wide strokes fading outwards, then the solid 2dp ring on the button's own edge.
            for (i in HALO downTo 1) {
                val grow = i * d; val f = 1f - i / (HALO + 1f)
                paint.strokeWidth = d * 1.6f; paint.color = color; paint.alpha = (a * 0.55f * f * f).toInt()
                val r = radius + grow
                c.drawRoundRect(b.left + pad - grow, b.top + pad - grow, b.right - pad + grow, b.bottom - pad + grow, r, r, paint)
            }
            paint.strokeWidth = 2 * d; paint.color = color; paint.alpha = a
            c.drawRoundRect(b.left + pad + d, b.top + pad + d, b.right - pad - d, b.bottom - pad - d, radius, radius, paint)
        }
        override fun setAlpha(alpha: Int) { a = alpha; invalidateSelf() }
        override fun getAlpha() = a
        override fun setColorFilter(f: android.graphics.ColorFilter?) {}
        @Suppress("OVERRIDE_DEPRECATION") override fun getOpacity() = android.graphics.PixelFormat.TRANSLUCENT
    }
    private val HALO = 6

    /** Removes [button]'s glow at once. */
    fun clearGlow(button: View) {
        val g = glows.remove(button) ?: return
        handler.removeCallbacks(g.hide); g.anim?.cancel(); button.overlay.remove(g.drawable)
    }

    /**
     * The result of a command that reaches the band. PENDING: neutral text, glow cleared. OK / FAIL: [status] turns green / red and, when [fire] is true,
     * [button] gets a glowing outline of that colour for about 4 s, then fading out; pass fire = false when only re-showing an old result
     * (a re-render, a rotation), which leaves any running glow alone. [button] may be null when it is not on screen.
     */
    fun bandResult(button: View?, status: TextView, text: CharSequence, outcome: Outcome, fire: Boolean = false) {
        status.text = text; status.visibility = if (text.isEmpty()) View.GONE else View.VISIBLE
        status.setTextColor(when (outcome) { Outcome.PENDING -> statusColor; Outcome.OK -> color(R.color.band_ok); Outcome.FAIL -> color(R.color.danger_strong) })
        if (button == null) return
        if (outcome == Outcome.PENDING) { clearGlow(button); return }
        if (!fire) return
        clearGlow(button)
        val pad = dp(HALO + 2)
        val h = button.height.takeIf { it > 0 } ?: dp(44)
        val g = GlowDrawable(color(if (outcome == Outcome.OK) R.color.band_ok else R.color.danger_strong), pad, minOf(dp(28), h / 2).toFloat())
        // The halo reaches past the button, so the parents inside the scrolled content must not clip it. Stop at the ScrollView:
        // unclipping it (or anything above) would let the scrolled content draw over the header and the tab bar.
        var p = button.parent; while (p is ViewGroup && p !is ScrollView) { p.clipChildren = false; p.clipToPadding = false; p = p.parent }
        g.setBounds(-pad, -pad, button.width + pad, button.height + pad)
        button.overlay.add(g)
        val hide = Runnable {
            val anim = android.animation.ValueAnimator.ofInt(255, 0).setDuration(500)
            anim.addUpdateListener { g.alpha = it.animatedValue as Int }
            anim.addListener(object : android.animation.AnimatorListenerAdapter() {
                var cancelled = false
                override fun onAnimationCancel(a: android.animation.Animator) { cancelled = true }
                override fun onAnimationEnd(a: android.animation.Animator) { if (!cancelled && glows[button]?.drawable === g) clearGlow(button) }
            })
            glows[button]?.anim = anim; anim.start()
        }
        glows[button] = Glow(g, hide)
        handler.postDelayed(hide, 4000)
    }
    fun gap(dp: Int) = View(ctx).apply { layoutParams = LinearLayout.LayoutParams(1, dp(dp)) }

    fun rounded(color: Int, radiusDp: Int) = GradientDrawable().apply { setColor(color); cornerRadius = dp(radiusDp).toFloat() }

    fun column() = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL }
    /** The prototype's .panel: #222, radius 22, 18dp padding. */
    fun card(vararg views: View): LinearLayout = column().apply {
        setBackgroundResource(R.drawable.bg_card); setPadding(dp(18), dp(18), dp(18), dp(18))
        layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(14) }
        views.forEach { addView(it) }
    }
    fun sectionLabel(text: CharSequence) = heading(text)
    /** A panel title (prototype h2, 19sp). */
    fun heading(title: CharSequence) = text(title, 19f, bold = true).apply { setPadding(0, 0, 0, dp(6)) }
    /** Title and subtitle on the left, [end] on the right (prototype .row). */
    fun titleRow(title: TextView, subtitle: TextView?, end: View?): LinearLayout = LinearLayout(ctx).apply {
        orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
        val left = column().apply { addView(title); subtitle?.let { addView(it) } }
        addView(left, LinearLayout.LayoutParams(0, -2, 1f))
        end?.let { (it.parent as? ViewGroup)?.removeView(it); addView(it, LinearLayout.LayoutParams(-2, -2).apply { marginStart = dp(12) }) }
    }

    private fun button(text: CharSequence, primary: Boolean, onClick: () -> Unit) = Button(ctx).apply {
        this.text = text; isAllCaps = false; stateListAnimator = null; textSize = 15f
        setBackgroundResource(if (primary) R.drawable.bg_button_primary else R.drawable.bg_button_secondary)
        setTextColor(if (primary) onAccent else color(R.color.text))
        minHeight = dp(44); minimumHeight = dp(44); minWidth = 0; minimumWidth = 0; maxLines = 1
        setPadding(dp(17), 0, dp(17), 0)
        layoutParams = LinearLayout.LayoutParams(-2, -2).apply { topMargin = dp(8) }
        setOnClickListener { onClick() }
    }
    /** Pill buttons side by side, as the prototype's .controls row (centred by default); they wrap to a new line when the width runs out. */
    fun row(vararg views: View, gravity: Int = Gravity.CENTER_HORIZONTAL): ViewGroup = FlowRow(ctx, dp(12), dp(10), gravity).apply {
        setPadding(0, dp(7), 0, dp(7))
        layoutParams = LinearLayout.LayoutParams(-1, -2)
        views.forEach { v -> (v.parent as? ViewGroup)?.removeView(v); addView(v, ViewGroup.MarginLayoutParams(-2, -2)) }
    }

    /** Lays children out left to right, wrapping like flex-wrap; each line is aligned by [align] (start, centre or end). */
    class FlowRow(ctx: Context, private val hGap: Int, private val vGap: Int, private val align: Int) : ViewGroup(ctx) {
        override fun onMeasure(widthSpec: Int, heightSpec: Int) {
            val max = MeasureSpec.getSize(widthSpec) - paddingLeft - paddingRight
            val wrap = MeasureSpec.getMode(widthSpec) != MeasureSpec.UNSPECIFIED
            var x = 0; var lineH = 0; var h = 0; var widest = 0
            for (i in 0 until childCount) {
                val c = getChildAt(i); if (c.visibility == View.GONE) continue
                c.measure(MeasureSpec.makeMeasureSpec(max.coerceAtLeast(0), MeasureSpec.AT_MOST), MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED))
                if (wrap && x > 0 && x + hGap + c.measuredWidth > max) { h += lineH + vGap; x = 0; lineH = 0 }
                x += (if (x > 0) hGap else 0) + c.measuredWidth; lineH = maxOf(lineH, c.measuredHeight); widest = maxOf(widest, x)
            }
            h += lineH
            setMeasuredDimension(resolveSize(widest + paddingLeft + paddingRight, widthSpec), resolveSize(h + paddingTop + paddingBottom, heightSpec))
        }
        override fun onLayout(changed: Boolean, l: Int, t: Int, r: Int, b: Int) {
            val max = r - l - paddingLeft - paddingRight
            val lines = ArrayList<MutableList<View>>(); var line = ArrayList<View>(); var x = 0
            for (i in 0 until childCount) {
                val c = getChildAt(i); if (c.visibility == View.GONE) continue
                if (line.isNotEmpty() && x + hGap + c.measuredWidth > max) { lines += line; line = ArrayList(); x = 0 }
                x += (if (line.isNotEmpty()) hGap else 0) + c.measuredWidth; line += c
            }
            if (line.isNotEmpty()) lines += line
            var y = paddingTop
            val horizontal = align and Gravity.HORIZONTAL_GRAVITY_MASK
            val rtl = layoutDirection == View.LAYOUT_DIRECTION_RTL
            for (ln in lines) {
                val w = ln.sumOf { it.measuredWidth } + hGap * (ln.size - 1); val lh = ln.maxOf { it.measuredHeight }
                var cx = paddingLeft + when (horizontal) {
                    Gravity.CENTER_HORIZONTAL -> (max - w) / 2
                    Gravity.END, Gravity.RIGHT -> if (rtl) 0 else max - w
                    else -> if (rtl) max - w else 0
                }
                for (c in ln) { val cy = y + (lh - c.measuredHeight) / 2; c.layout(cx, cy, cx + c.measuredWidth, cy + c.measuredHeight); cx += c.measuredWidth + hGap }
                y += lh + vGap
            }
        }
    }
    fun enable(view: View, on: Boolean) { view.isEnabled = on; view.alpha = if (on) 1f else .4f }
    /** Small round chip, e.g. "SYNC" or "Band read · 5 apps". */
    fun chip(text: CharSequence) = text(text, 11f, 0xFFDDDDDD.toInt()).apply {
        setBackgroundResource(R.drawable.bg_chip); setPadding(dp(10), dp(5), dp(10), dp(5))
        layoutParams = LinearLayout.LayoutParams(-2, -2)
    }
    fun primary(text: CharSequence, onClick: () -> Unit) = button(text, true, onClick)
    fun secondary(text: CharSequence, onClick: () -> Unit) = button(text, false, onClick)

    /** A full-width selector (prototype .selector): shows the current choice and opens a single-choice list. */
    fun selector(title: String, options: List<String>, selected: () -> Int, onPick: (Int) -> Unit) = TextView(ctx).apply {
        textSize = 15f; setTextColor(color(R.color.text)); gravity = Gravity.CENTER_VERTICAL
        setBackgroundResource(R.drawable.bg_select); setPadding(dp(15), 0, dp(15), 0)
        layoutParams = LinearLayout.LayoutParams(-1, dp(50)).apply { topMargin = dp(8) }
        fun refresh() { text = options.getOrElse(selected()) { "" } + "  ▾" }
        refresh()
        setOnClickListener {
            AppDialog.Builder(ctx).setTitle(title).setSingleChoiceItems(options.toTypedArray(), selected()) { d, which -> onPick(which); refresh(); d.dismiss() }
                .setNegativeButton(R.string.cancel, null).show()
        }
    }
    /** A text field (prototype input: #383838, radius 12). */
    fun input(hint: CharSequence, uri: Boolean = false) = EditText(ctx).apply {
        this.hint = hint; setSingleLine(true); textSize = 15f
        setTextColor(color(R.color.text)); setHintTextColor(color(R.color.text_secondary))
        inputType = if (uri) InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI else InputType.TYPE_CLASS_TEXT
        background = rounded(0xFF383838.toInt(), 12); setPadding(dp(13), dp(13), dp(13), dp(13))
        layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(8); bottomMargin = dp(8) }
    }
    /** An inline confirmation (prototype .dialog): title, one line, Cancel and the action. Hidden until shown. */
    fun confirm(title: CharSequence, message: CharSequence, action: CharSequence, onConfirm: () -> Unit): LinearLayout {
        val box = column().apply { background = rounded(0xFF303030.toInt(), 22); setPadding(dp(20), dp(20), dp(20), dp(12)); visibility = View.GONE
            layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(18) } }
        box.addView(heading(title)); box.addView(body(message))
        box.addView(row(secondary(ctx.getString(R.string.cancel)) { box.visibility = View.GONE }, primary(action) { box.visibility = View.GONE; onConfirm() }, gravity = Gravity.END))
        return box
    }

    /** A section whose body is hidden until its header is tapped (prototype details/summary: the arrow before the label). */
    class Collapsible(val view: LinearLayout, private val body: LinearLayout, private val arrow: TextView, private val label: TextView) {
        var onExpand: (() -> Unit)? = null
        fun expand(on: Boolean = true) { val wasOpen = expanded; body.visibility = if (on) View.VISIBLE else View.GONE; arrow.text = if (on) "▾" else "▸"; if (on && !wasOpen) onExpand?.invoke() }
        val expanded get() = body.visibility == View.VISIBLE
        fun title(text: CharSequence) { label.text = text }
    }
    /** A square white-outlined box that sets one block of instructions apart. */
    fun outlinedBox(): LinearLayout = column().apply {
        setBackgroundResource(R.drawable.bg_box_outline); setPadding(dp(14), dp(12), dp(14), dp(12))
        layoutParams = LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(10); bottomMargin = dp(6) }
    }

    fun collapsible(title: CharSequence, vararg views: View): Collapsible {
        val arrow = text("▸", 33f, 0xFFDDDDDD.toInt()).apply { minWidth = dp(36); gravity = Gravity.CENTER }
        val label = text(title, 15f, 0xFFDDDDDD.toInt())
        val head = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; minimumHeight = dp(44)
            setBackgroundResource(R.drawable.bg_row)
            addView(arrow); addView(label, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = dp(4) })
        }
        val body = column().apply { visibility = View.GONE; views.forEach { addView(it) } }
        val c = Collapsible(column().apply { setPadding(0, dp(6), 0, 0); addView(head); addView(body) }, body, arrow, label)
        head.setOnClickListener { c.expand(!c.expanded) }
        return c
    }

    /** A card section heading with its disclosure arrow following the title. */
    fun sectionCollapsible(title: CharSequence, vararg views: View): Collapsible {
        val label = heading(title).apply { setPadding(0, 0, 0, 0); includeFontPadding = false; gravity = Gravity.CENTER_VERTICAL }
        val arrow = text("▸", 24f, color(R.color.text_secondary)).apply { setPadding(dp(8), 0, 0, 0); includeFontPadding = false; gravity = Gravity.CENTER_VERTICAL }
        val head = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; minimumHeight = dp(48)
            setBackgroundResource(R.drawable.bg_row)
            addView(label); addView(arrow)
        }
        val body = column().apply { visibility = View.GONE; views.forEach { addView(it) } }
        val c = Collapsible(column().apply { addView(head); addView(body) }, body, arrow, label)
        head.setOnClickListener { c.expand(!c.expanded) }
        return c
    }

    fun sectionCard(section: Collapsible) = card(section.view).apply { setPadding(dp(18), dp(6), dp(18), dp(6)) }

    /** A message line; hidden until [show] gives it text. */
    fun note() = text("", 13f, statusColor).apply { setPadding(0, dp(10), 0, 0); visibility = View.GONE }
    fun show(note: TextView, text: CharSequence) { note.text = text; note.visibility = if (text.isEmpty()) View.GONE else View.VISIBLE }

    private fun scroll(col: LinearLayout) = ScrollView(ctx).apply { isFillViewport = true; clipToPadding = false; addView(col, ViewGroup.LayoutParams(-1, -2)) }

    /** A tab screen: "FIT3 COMPANION", the 27sp title, the subtitle, then the panels the caller adds to the returned column. */
    fun screen(title: CharSequence, subtitle: CharSequence): Pair<ScrollView, LinearLayout> {
        val col = column().apply { setPadding(dp(22), dp(28), dp(22), dp(26)) }
        col.addView(eyebrow("FIT3 COMPANION"))
        col.addView(text(title, 27f, bold = true).apply { setPadding(0, dp(12), 0, dp(6)) })
        col.addView(text(subtitle, 15f, color(R.color.text_secondary)))
        return scroll(col) to col
    }
    /** Centers the drawn glyph itself; font line metrics can otherwise shift symbols inside round controls. */
    fun centeredGlyph(glyph: String, size: Float, backgroundId: Int, onClick: () -> Unit): TextView =
        object : TextView(ctx) {
            override fun onDraw(canvas: android.graphics.Canvas) {
                val bounds = android.graphics.Rect()
                val value = text.toString()
                paint.getTextBounds(value, 0, value.length, bounds)
                paint.color = currentTextColor
                canvas.drawText(value, (width - bounds.width()) / 2f - bounds.left, (height - bounds.height()) / 2f - bounds.top, paint)
            }
        }.apply {
            text = glyph; textSize = size; gravity = Gravity.CENTER; includeFontPadding = false
            setTextColor(color(R.color.text)); setBackgroundResource(backgroundId)
            minWidth = dp(44); minHeight = dp(44); minimumWidth = dp(44); minimumHeight = dp(44)
            setOnClickListener { onClick() }
        }

    /** A sub-screen: the round back button beside "GALAXY FIT3" and the title, then the subtitle (prototype .top). */
    fun subScreen(title: CharSequence, subtitle: CharSequence?, backLabel: String, onBack: () -> Unit): Pair<ScrollView, LinearLayout> {
        val col = column().apply { setPadding(dp(22), dp(28), dp(22), dp(26)) }
        val back = android.widget.ImageView(ctx).apply {
            setImageResource(R.drawable.ic_back_arrow); scaleType = android.widget.ImageView.ScaleType.CENTER
            setColorFilter(color(R.color.text)); setBackgroundResource(R.drawable.bg_back)
            minimumWidth = dp(44); minimumHeight = dp(44)
            contentDescription = "Back to $backLabel"; isClickable = true; isFocusable = true
            setOnClickListener { onBack() }
        }
        val top = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL
            addView(back, LinearLayout.LayoutParams(dp(44), dp(44)))
            addView(column().apply { addView(eyebrow("GALAXY FIT3")); addView(text(title, 19f, bold = true).apply { tag = "title" }) }, LinearLayout.LayoutParams(-2, -2).apply { marginStart = dp(12) })
        }
        col.addView(top, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = dp(28) })
        if (subtitle != null) col.addView(text(subtitle, 15f, color(R.color.text_secondary)).apply { tag = "subtitle" })
        return scroll(col) to col
    }
    fun eyebrow(text: CharSequence) = text(text, 12f, color(R.color.text_secondary)).apply { letterSpacing = .06f }
}
