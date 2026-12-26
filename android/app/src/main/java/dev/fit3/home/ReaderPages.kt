// SPDX-License-Identifier: Apache-2.0
// Derived from fit3-reader (z4hida1i, Apache-2.0): phone/src/fit3/reader/Pages.java, ported to Kotlin; the newer Android APIs are guarded for minSdk 26.
package dev.fit3.home

import android.content.ContentResolver
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ImageDecoder
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.pdf.PdfRenderer
import android.net.Uri
import android.os.Build
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import android.text.Layout
import android.text.StaticLayout
import android.text.TextDirectionHeuristics
import android.text.TextPaint
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.nio.ByteBuffer
import java.text.Normalizer
import java.util.Locale

/** Turns a chosen file or text into pages the size of the band's screen. The phone draws the letters, so any language works. */
class ReaderPages(private val ctx: Context, private val textPx: Int, private val exactPdf: Boolean, private val cleanScans: Boolean, private val step: (done: Int, of: Int) -> Unit) {
    /** Something the user should know about the result. */
    var note = ""

    @Throws(IOException::class)
    fun file(uri: Uri): ReaderFormat.Packed {
        val cr = ctx.contentResolver; val name = name(cr, uri); val mime = cr.getType(uri); val plain = name.replace(Regex("\\.[A-Za-z0-9]{1,5}$"), "")
        val data: ByteArray
        try {
            val input = cr.openInputStream(uri) ?: throw IOException("The file cannot be opened.")
            input.use {
                val o = ByteArrayOutputStream(); val b = ByteArray(65536)
                while (true) { val n = it.read(b); if (n <= 0) break; o.write(b, 0, n); if (o.size() > ReaderFormat.FILE_MAX) throw IOException("Files over 60 MB are not supported.") }
                data = o.toByteArray()
            }
        } catch (e: SecurityException) { throw IOException("No permission to open this file. Choose it again.") }
        if (data.isEmpty()) throw IOException("This file is empty.")
        if (ReaderExtract.isPdf(data)) return pdf(data, title(plain, "PDF"))
        if ((mime != null && mime.startsWith("image/")) || name.lowercase(Locale.ROOT).matches(Regex(".*\\.(png|jpe?g|webp|gif|bmp|heic|heif|avif)$"))) return image(data, title(plain, "Picture"))
        return text(ReaderExtract.text(name, data), title(plain, "Document"))
    }

    // ---- writing ----
    @Throws(IOException::class)
    fun text(raw: String, title: String): ReaderFormat.Packed {
        val t = ReaderExtract.tidy(raw); if (t.isEmpty()) throw IOException("There is no text in this file.")
        val out = ReaderFormat.Packed(title, TEXT, ReaderFormat.PPC_MAX)
        val p = TextPaint(Paint.ANTI_ALIAS_FLAG); p.color = Color.BLACK; p.textSize = textPx.toFloat()
        val bm = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888); val c = Canvas(bm); val px = IntArray(W * H)
        val room = H - PAD_TOP - PAD_BOTTOM; var y = 0; val total = t.length; var any = false; c.drawColor(Color.WHITE)
        var at = 0
        while (at < total) {                          // laid out in parts of whole paragraphs, so a long book does not need one huge layout
            var end = minOf(total, at + 8000)
            if (end < total) { val nl = t.lastIndexOf('\n', end); if (nl > at) end = nl + 1 else { val sp = t.lastIndexOf(' ', end); if (sp > at) end = sp + 1 } }
            var part = t.substring(at, end); if (part.endsWith("\n")) part = part.substring(0, part.length - 1)
            val l = StaticLayout.Builder.obtain(part, 0, part.length, p, W - 2 * PAD_X).setLineSpacing(0f, 1.08f).setIncludePad(false).setTextDirection(TextDirectionHeuristics.FIRSTSTRONG_LTR)
                .setBreakStrategy(Layout.BREAK_STRATEGY_SIMPLE).setHyphenationFrequency(Layout.HYPHENATION_FREQUENCY_NONE).build()
            for (i in 0 until l.lineCount) {
                val top = l.getLineTop(i); val h = l.getLineBottom(i) - top; val blank = part.substring(l.getLineStart(i), l.getLineEnd(i)).isBlank()
                if (blank && y == 0) continue         // no empty lines at the top of a page
                if (y + h > room && y > 0) {
                    page(out, bm, px, c); y = 0; any = false
                    if (blank) continue
                    if (out.full()) { note = "Only the first ${out.pages} pages fit."; bm.recycle(); return out }
                }
                c.save(); c.clipRect(0, PAD_TOP + y, W, PAD_TOP + y + h); c.translate(PAD_X.toFloat(), (PAD_TOP + y - top).toFloat()); l.draw(c); c.restore(); y += h; any = any || !blank
            }
            at = end; step(at, total)
        }
        if (any) page(out, bm, px, c)
        bm.recycle()
        return out
    }

    private fun page(out: ReaderFormat.Packed, bm: Bitmap, px: IntArray, c: Canvas) {
        bm.getPixels(px, 0, W, 0, 0, W, H)
        out.add(ReaderFormat.inkPage(px, W, H) ?: throw IOException("A page is too detailed for the band."))
        c.drawColor(Color.WHITE)
    }

    // ---- PDF ----
    private fun pdf(data: ByteArray, title: String): ReaderFormat.Packed {
        ctx.cacheDir.listFiles { _, f -> f.startsWith("doc") && f.endsWith(".pdf") }?.forEach { it.delete() }          // left when the app was closed half-way
        val tmp = java.io.File.createTempFile("doc", ".pdf", ctx.cacheDir)        // some apps share streams the renderer cannot seek in
        try {
            tmp.writeBytes(data)
            try {
                ParcelFileDescriptor.open(tmp, ParcelFileDescriptor.MODE_READ_ONLY).use { fd -> PdfRenderer(fd).use { r ->
                    val n = r.pageCount
                    if (!exactPdf && Build.VERSION.SDK_INT >= 35) {
                        val (all, blank) = pdfText(r, n)
                        if (all.replace(Regex("\\s"), "").length >= 25 * n && blank * 2 <= n) {
                            val out = text(all, title)
                            if (blank > 0) note = (if (note.isEmpty()) "" else "$note ") + blank + (if (blank == 1) " page" else " pages") + " had little or no text. To see every page as it looks, choose Exact pages and send it again."
                            return out
                        }
                        note = if (blank == n) "This PDF has no readable text, so its pages were sent as pictures." else "Most pages of this PDF are pictures, so all were sent as pictures."
                    }
                    val out = ReaderFormat.Packed(title, PDF, 2)
                    var i = 0
                    while (i < n && !out.full()) { r.openPage(i).use { out.add(pdfPage(it, cleanScans)) }; i++; step(i, n) }
                    if (out.pages < n) note = "Only the first ${out.pages} pages fit."
                    return out
                } }
            } catch (e: SecurityException) { throw IOException("This PDF has a password. Remove it first.") }
        } finally { tmp.delete() }
    }

    /** The text of every page (Android 15 and later) and how many pages hold almost none. */
    @android.annotation.TargetApi(35)
    private fun pdfText(r: PdfRenderer, n: Int): Pair<String, Int> {
        val b = StringBuilder(); var blank = 0
        for (i in 0 until n) {
            r.openPage(i).use { p ->
                val one = StringBuilder(); for (t in p.textContents) one.append(t.text).append('\n')
                if (one.toString().trim().length < 25) blank++
                b.append(ReaderExtract.reflow(one.toString())).append("\n\n")
            }
            step(i, 2 * n)
        }
        return Pair(b.toString(), blank)
    }

    /** One page without its empty margins, as large as the band can hold; a wide page is turned on its side. */
    private fun pdfPage(p: PdfRenderer.Page, clean: Boolean): ByteArray {
        val small = minOf(1f, 400f / maxOf(p.width, p.height)); val sw = maxOf(1, Math.round(p.width * small)); val sh = maxOf(1, Math.round(p.height * small))
        val px = render(p, Matrix().also { it.setScale(small, small) }, sw, sh)
        var paper = if (clean) ReaderScan.paper(px, sw, sh) else null
        if (paper != null && !ReaderScan.useful(paper)) paper = null
        if (paper != null) ReaderScan.clean(px, sw, sh, paper, 0f, 0f, 1f, 1f)
        val row = IntArray(sh); val col = IntArray(sw)
        for (y in 0 until sh) for (x in 0 until sw) { val c = px[y * sw + x]; if ((c shr 8 and 255) < 235 || (c shr 16 and 255) < 235 || (c and 255) < 235) { row[y]++; col[x]++ } }
        val few = if (paper == null) 1 else 2      // in a scan, one dark dot is dust
        var x0 = 0; var y0 = 0; var x1 = sw - 1; var y1 = sh - 1
        while (x0 < sw && col[x0] < few) x0++; while (x1 >= 0 && col[x1] < few) x1--; while (y0 < sh && row[y0] < few) y0++; while (y1 >= 0 && row[y1] < few) y1--
        if (x1 < x0 || y1 < y0) { x0 = 0; y0 = 0; x1 = sw - 1; y1 = sh - 1 }
        x0 = maxOf(0, x0 - 4); y0 = maxOf(0, y0 - 4); x1 = minOf(sw - 1, x1 + 4); y1 = minOf(sh - 1, y1 + 4)
        val left = x0 / small; val top = y0 / small; val w = (x1 + 1 - x0) / small; val h = (y1 + 1 - y0) / small; val turn = paper == null && w > h * 1.15f
        var shrink = 1f; var fine = true
        while (shrink > 0.3f) {
            val s = shrink * minOf((if (fine) 1184f else 768f) / (if (turn) h else w), (if (fine) 1672f else 1086f) / (if (turn) w else h))
            val tw = maxOf(2, ((if (turn) h else w) * s).toInt()); val th = maxOf(2, ((if (turn) w else h) * s).toInt())
            val m = Matrix(); m.setTranslate(-left, -top); if (turn) { m.postRotate(90f); m.postTranslate(h, 0f) }; m.postScale(s, s)
            val big = render(p, m, tw, th)
            if (paper != null) ReaderScan.clean(big, tw, th, paper, left / p.width, top / p.height, w / p.width, h / p.height)
            if (fine && shrink == 1f && ReaderFormat.shaded(big, tw, th)) { fine = false; continue }      // a page of photos: more greys, fewer pixels
            val out = if (fine) ReaderFormat.finePage(big, tw, th) else ReaderFormat.inkPage(big, tw, th); if (out != null) return out
            shrink *= 0.8f
        }
        throw IOException("A page is too detailed for the band.")
    }

    private fun render(p: PdfRenderer.Page, m: Matrix, w: Int, h: Int): IntArray {
        val b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888); b.eraseColor(Color.WHITE); p.render(b, null, m, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY)
        val px = IntArray(w * h); b.getPixels(px, 0, w, 0, 0, w, h); b.recycle(); return px
    }

    // ---- pictures ----
    private fun image(data: ByteArray, title: String): ReaderFormat.Packed {
        val b = try { decode(data) } catch (e: IOException) { throw e } catch (e: RuntimeException) { throw IOException("This picture cannot be opened.") } ?: throw IOException("This picture cannot be opened.")
        val w = b.width; val h = b.height; val out = ReaderFormat.Packed(title, IMAGE, 1)
        if (h > w * 2.6f) {                           // a long screenshot: several pages, each overlapping the last a little
            val part = Math.round(w * 804f / 512f); val move = part - part / 16; var y = 0
            while (y < h && !out.full()) { out.add(picture(b, y, minOf(part, h - y))); step(minOf(h, y + part), h); if (y + part >= h) break; y += move }
        } else { out.add(picture(b, 0, h)); step(1, 1) }
        b.recycle(); return out
    }

    private fun decode(data: ByteArray): Bitmap? {
        if (Build.VERSION.SDK_INT >= 28) return decodeNew(data)
        val o = BitmapFactory.Options(); o.inJustDecodeBounds = true; BitmapFactory.decodeByteArray(data, 0, data.size, o)
        if (o.outWidth <= 0 || o.outHeight <= 0) return null
        var sample = 1; while (o.outWidth.toDouble() * o.outHeight / (sample.toDouble() * sample) > 9e6) sample *= 2
        val f = BitmapFactory.Options(); f.inSampleSize = sample
        return BitmapFactory.decodeByteArray(data, 0, data.size, f)
    }

    @android.annotation.TargetApi(28)
    private fun decodeNew(data: ByteArray): Bitmap = ImageDecoder.decodeBitmap(ImageDecoder.createSource(ByteBuffer.wrap(data))) { d, info, _ ->
        d.allocator = ImageDecoder.ALLOCATOR_SOFTWARE; val w = info.size.width; val h = info.size.height; val s = minOf(1.0, Math.sqrt(9e6 / (w.toDouble() * h)))
        d.setTargetSize(maxOf(1, (w * s).toInt()), maxOf(1, (h * s).toInt()))
    }

    private fun picture(src: Bitmap, y: Int, h: Int): ByteArray {
        val w = src.width; val turn = w > h * 1.15f; val rw = if (turn) h.toFloat() else w.toFloat(); val rh = if (turn) w.toFloat() else h.toFloat()
        val s = minOf(512f / rw, 804f / rh); val tw = maxOf(8, Math.round(rw * s)); val th = maxOf(8, Math.round(rh * s))
        val b = Bitmap.createBitmap(tw, th, Bitmap.Config.ARGB_8888); b.eraseColor(Color.WHITE)
        val m = Matrix(); m.setTranslate(0f, -y.toFloat()); if (turn) { m.postRotate(90f); m.postTranslate(h.toFloat(), 0f) }; m.postScale(s, s)
        var use = src; var fine = s; while (fine < 0.5f) fine *= 2               // halve first: one big step down would drop thin lines
        if (fine != s) {
            val k = s / fine; var q = 1f
            while (q > k * 1.01f) { val n = Bitmap.createScaledBitmap(use, maxOf(1, use.width / 2), maxOf(1, use.height / 2), true); if (use !== src) use.recycle(); use = n; q /= 2 }
            m.preScale(w.toFloat() / use.width, src.height.toFloat() / use.height)
        }
        Canvas(b).drawBitmap(use, m, Paint(Paint.FILTER_BITMAP_FLAG or Paint.ANTI_ALIAS_FLAG)); if (use !== src) use.recycle()
        val px = IntArray(tw * th); b.getPixels(px, 0, tw, 0, 0, tw, th)
        val out = ReaderFormat.colourPage(px, tw, th) { q -> val o = ByteArrayOutputStream(); if (!b.compress(Bitmap.CompressFormat.JPEG, q, o)) throw IOException("This picture cannot be converted."); o.toByteArray() }
        b.recycle(); return out
    }

    companion object {
        const val W = 256; const val H = 402; const val PAD_X = 13; const val PAD_TOP = 14; const val PAD_BOTTOM = 12
        const val TEXT = 1; const val PDF = 2; const val IMAGE = 3

        /** A title the band can show: Latin letters only (the band's font), from a file name. */
        fun title(name: String, fallback: String): String {
            val t = if (Build.VERSION.SDK_INT >= 29) try { transliterate(name) } catch (e: RuntimeException) { name } else name
            val plain = Normalizer.normalize(t, Normalizer.Form.NFD).replace(Regex("\\p{M}+"), "")
            return ReaderFormat.title(plain, fallback)
        }

        @android.annotation.TargetApi(29)
        private fun transliterate(s: String): String = android.icu.text.Transliterator.getInstance("Any-Latin; Latin-ASCII").transliterate(s)

        fun name(cr: ContentResolver, uri: Uri): String {
            try { cr.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { if (it.moveToFirst() && it.getString(0) != null) return it.getString(0) } } catch (e: RuntimeException) { /* below */ }
            val p = uri.lastPathSegment ?: return "file"; return p.substring(p.lastIndexOf('/') + 1)
        }
    }
}
