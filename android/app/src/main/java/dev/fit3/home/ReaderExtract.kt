// SPDX-License-Identifier: Apache-2.0
// Derived from fit3-reader (z4hida1i, Apache-2.0): phone/src/fit3/reader/Extract.java and Scan.java, ported to Kotlin.
package dev.fit3.home

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.charset.CharacterCodingException
import java.nio.charset.Charset
import java.nio.charset.StandardCharsets
import java.util.TreeMap
import java.util.regex.Matcher
import java.util.regex.Pattern
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream

/** Text out of the common document files: txt, md, csv, html, docx, odt, pptx, xlsx, epub. Pure JVM: the unit tests run on a PC. */
object ReaderExtract {
    private const val LIMIT = 40 shl 20

    fun isPdf(b: ByteArray) = String(b, 0, minOf(b.size, 1024), StandardCharsets.ISO_8859_1).contains("%PDF-")

    @Throws(IOException::class)
    fun text(name: String, b: ByteArray): String {
        if (b.size > 3 && b[0] == 'P'.code.toByte() && b[1] == 'K'.code.toByte() && b[2].toInt() == 3) return tidy(zip(b))
        if (b.size > 3 && (b[0].toInt() and 255) == 0xD0 && (b[1].toInt() and 255) == 0xCF) throw IOException("Old Office files (.doc, .xls, .ppt) are not supported. Save it as PDF or .docx first.")
        val t = decode(b); var nul = 0; for (i in 0 until minOf(t.length, 4000)) if (t[i].code == 0) nul++
        if (nul > 0) throw IOException("This kind of file is not supported.")
        val low = name.lowercase(java.util.Locale.ROOT); val head = t.substring(0, minOf(t.length, 500)).lowercase(java.util.Locale.ROOT)
        if (low.endsWith(".rtf") || head.startsWith("{\\rtf")) throw IOException("RTF is not supported. Save it as PDF or .docx first.")
        return tidy(if (low.matches(Regex(".*\\.x?html?$")) || head.contains("<html") || head.contains("<!doctype html")) html(t) else t)
    }

    fun decode(b: ByteArray): String {
        if (b.size >= 2 && (b[0].toInt() and 255) == 0xFF && (b[1].toInt() and 255) == 0xFE) return String(b, 2, b.size - 2, StandardCharsets.UTF_16LE)
        if (b.size >= 2 && (b[0].toInt() and 255) == 0xFE && (b[1].toInt() and 255) == 0xFF) return String(b, 2, b.size - 2, StandardCharsets.UTF_16BE)
        val from = if (b.size >= 3 && (b[0].toInt() and 255) == 0xEF && (b[1].toInt() and 255) == 0xBB) 3 else 0
        return try { StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(b, from, b.size - from)).toString() } catch (e: CharacterCodingException) { String(b, Charset.forName("windows-1252")) }
    }

    fun tidy(t: String): String = t.replace("\r\n", "\n").replace('\r', '\n').replace('\u00a0', ' ').replace("\t", "  ")
        .replace(Regex("[\\x00-\\x08\\x0b-\\x1f]"), "").replace(Regex("(?m)[ ]+\$"), "").replace(Regex("\n{3,}"), "\n\n").trim()

    private fun zip(b: ByteArray): String {
        val f = TreeMap<String, ByteArray>(); var total = 0L
        ZipInputStream(ByteArrayInputStream(b)).use { z ->
            var e: ZipEntry? = z.nextEntry
            while (e != null) {
                if (e.name.lowercase(java.util.Locale.ROOT).matches(Regex(".*\\.(xml|opf|x?html?|rels)$"))) {
                    val o = ByteArrayOutputStream(); val q = ByteArray(16384)
                    while (true) { val n = z.read(q); if (n <= 0) break; o.write(q, 0, n); total += n; if (total > LIMIT) throw IOException("This file is too large.") }
                    f[e.name] = o.toByteArray()
                }
                e = z.nextEntry
            }
        }
        if (f.containsKey("word/document.xml")) return xml(s(f, "word/document.xml"), "w:p", "<w:(br|cr)\\b[^>]*>", "<w:tab\\b[^>]*/>")
        if (f.containsKey("META-INF/container.xml")) return epub(f)
        if (f.containsKey("xl/workbook.xml")) return sheet(f)
        val out = StringBuilder(); var i = 1
        while (f.containsKey("ppt/slides/slide$i.xml")) { out.append("Slide ").append(i).append("\n").append(xml(s(f, "ppt/slides/slide$i.xml"), "a:p", "<a:br\\b[^>]*>", "\u0001")).append("\n\n"); i++ }
        if (out.isNotEmpty()) return out.toString()
        if (f.containsKey("content.xml")) return xml(s(f, "content.xml").replace(Regex("(?s)^.*?<office:body"), "<office:body").replace("</text:h>", "</text:p>"), "text:p", "<text:line-break\\b[^>]*>", "<text:(tab|s)\\b[^>]*>")
        throw IOException("This kind of file is not supported.")
    }
    private fun s(f: Map<String, ByteArray>, n: String) = String(f[n]!!, StandardCharsets.UTF_8)
    private fun xml(x: String, para: String, br: String, tab: String): String =
        unescape(x.replace(Regex("<w:del\\b[^>]*/>"), "").replace(Regex("(?s)<(w:instrText|w:del)\\b.*?</\\1>"), "").replace(Regex("[\r\n]+"), "").replace(Regex(br), "\n").replace(Regex(tab), "  ")
            .replace("</$para>", "\n").replace("</w:tc>", " | ").replace(Regex("\n \\| "), " | ").replace(Regex("<[^>]*>"), ""))

    private fun epub(f: Map<String, ByteArray>): String {
        var m = Pattern.compile("full-path=\"([^\"]+)\"").matcher(s(f, "META-INF/container.xml")); if (!m.find() || !f.containsKey(m.group(1))) throw IOException("This EPUB is damaged.")
        val opf = m.group(1)!!; val base = if (opf.contains("/")) opf.substring(0, opf.lastIndexOf('/') + 1) else ""; val x = s(f, opf); val item = TreeMap<String, String>(); val out = StringBuilder()
        m = Pattern.compile("<(?:\\w+:)?item\\s[^>]*>").matcher(x); while (m.find()) { val id = attr(m.group(), "id"); val h = attr(m.group(), "href"); if (id != null && h != null) item[id] = h }
        m = Pattern.compile("<(?:\\w+:)?itemref\\s[^>]*>").matcher(x)
        while (m.find()) { val h = item[attr(m.group(), "idref") + ""] ?: continue; val p = base + java.net.URLDecoder.decode(h.replace("+", "%2B"), "UTF-8"); if (f.containsKey(p)) out.append(html(s(f, p))).append("\n\n") }
        if (out.toString().trim().isEmpty()) throw IOException("No text found. The book may be copy protected."); return out.toString()
    }
    private fun attr(tag: String, name: String): String? { val m = Pattern.compile("\\s$name=[\"']([^\"']*)").matcher(tag); return if (m.find()) unescape(m.group(1)!!) else null }

    private fun sheet(f: Map<String, ByteArray>): String {
        val shared = ArrayList<String>()
        if (f.containsKey("xl/sharedStrings.xml")) { val m = Pattern.compile("(?s)<si>(.*?)</si>").matcher(s(f, "xl/sharedStrings.xml")); while (m.find()) shared.add(unescape(m.group(1)!!.replace(Regex("<[^>]*>"), ""))) }
        val out = StringBuilder(); var i = 1
        while (f.containsKey("xl/worksheets/sheet$i.xml")) {
            if (i > 1) out.append("\nSheet ").append(i).append("\n")
            val r = Pattern.compile("(?s)<row\\b.*?</row>").matcher(s(f, "xl/worksheets/sheet$i.xml"))
            while (r.find()) {
                val row = StringBuilder(); val c = Pattern.compile("(?s)<c\\b([^>]*[^/])>(.*?)</c>").matcher(r.group())
                while (c.find()) {
                    val v = Pattern.compile("(?s)<(v|t)\\b[^>]*>(.*?)</\\1>").matcher(c.group(2)!!); if (!v.find()) continue; var q = unescape(v.group(2)!!)
                    if (c.group(1)!!.contains("t=\"s\"")) q = try { shared[q.trim().toInt()] } catch (e: RuntimeException) { "" }
                    if (row.isNotEmpty()) row.append(" | "); row.append(q)
                }
                if (row.isNotEmpty()) out.append(row).append("\n")
            }
            i++
        }
        return out.toString()
    }

    fun html(h: String): String =
        unescape(h.replace(Regex("(?is)<(script|style|head|svg)\\b.*?</\\1>"), " ").replace(Regex("(?s)<!--.*?-->"), " ").replace(Regex("\\s+"), " ").replace(Regex("(?i)<br\\b[^>]*>"), "\n").replace(Regex("(?i)<li\\b[^>]*>"), "\n- ")
            .replace(Regex("(?i)</(p|div|h[1-6]|tr|ul|ol|table|blockquote|section)>"), "\n\n").replace(Regex("(?i)</t[dh]>"), " | ").replace(Regex("<[^>]*>"), "")).replace(Regex("\n +"), "\n")

    fun unescape(t: String): String {
        val m = Pattern.compile("&(#x?[0-9a-fA-F]+|\\w+);").matcher(t); val b = StringBuffer()
        while (m.find()) {
            val e = m.group(1)!!
            val r = when (e) {
                "amp" -> "&"; "lt" -> "<"; "gt" -> ">"; "quot" -> "\""; "apos" -> "'"; "nbsp" -> " "; "mdash" -> "\u2014"; "ndash" -> "\u2013"
                "rsquo" -> "\u2019"; "lsquo" -> "\u2018"; "ldquo" -> "\u201c"; "rdquo" -> "\u201d"; "hellip" -> "\u2026"; "copy" -> "\u00a9"
                else -> if (e[0] == '#') try { String(Character.toChars(if (e[1] == 'x') e.substring(2).toInt(16) else e.substring(1).toInt())) } catch (x: RuntimeException) { "" } else m.group()
            }
            m.appendReplacement(b, Matcher.quoteReplacement(r))
        }
        m.appendTail(b); return b.toString()
    }

    /** A PDF's text keeps the line ends of the printed page; joins them back into paragraphs. */
    fun reflow(t: String): String {
        val l = tidy(t).split("\n"); var max = 0; for (s in l) max = maxOf(max, minOf(s.length, 120)); val b = StringBuilder()
        for (i in l.indices) {
            val s = l[i].trim(); b.append(s); if (i + 1 == l.size) break; val n = l[i + 1].trim()
            if (s.isEmpty() || n.isEmpty() || s.length < max * 0.6 || n.matches(Regex("^([-*\u2022\u25cf]|\\(?[0-9a-zA-Z]{1,3}[.)]) .*"))) b.append('\n')
            else if (s.endsWith("-") && Character.isLowerCase(n[0])) b.setLength(b.length - 1)
            else b.append(' ')
        }
        return b.toString().replace(Regex("\n{3,}"), "\n\n")
    }
}

/** Makes a scanned page look like print: grey or yellow paper, shadows and speckles become white, writing becomes darker. Pure JVM. */
object ReaderScan {
    private const val CELL = 16                    // the page is measured in about CELL x CELL parts
    /** The brightness of the paper in each part of a page, from any rendering of that page. */
    class Paper { val level = IntArray(CELL * CELL); var whole = 0 }

    private fun lum(p: Int) = (77 * (p shr 16 and 255) + 150 * (p shr 8 and 255) + 29 * (p and 255)) shr 8
    private fun high(hist: IntArray, n: Int): Int { var left = n / 5; for (v in 255 downTo 1) { left -= hist[v]; if (left < 0) return v }; return 0 }      // brighter than 4 of 5 pixels

    fun paper(argb: IntArray, w: Int, h: Int): Paper {
        val p = Paper(); val all = IntArray(256); val hist = IntArray(256)
        for (c in argb) all[lum(c)]++
        p.whole = high(all, w * h)
        for (cy in 0 until CELL) for (cx in 0 until CELL) {
            val x0 = w * cx / CELL; val x1 = w * (cx + 1) / CELL; val y0 = h * cy / CELL; val y1 = h * (cy + 1) / CELL; hist.fill(0)
            for (y in y0 until y1) for (x in x0 until x1) hist[lum(argb[y * w + x])]++
            val v = if ((x1 - x0) * (y1 - y0) == 0) p.whole else high(hist, (x1 - x0) * (y1 - y0)); p.level[cy * CELL + cx] = if (v < p.whole * 3 / 4) p.whole else v      // a photo or a dark box is not paper in shadow
        }
        return p
    }
    /** False for pages that should stay as they are: dark ones, and clean white ones. */
    fun useful(p: Paper): Boolean { if (p.whole < 130) return false; if (p.whole < 250) return true; for (v in p.level) if (v < 246) return true; return false }

    /** Rewrites the pixels as grey. left, top, pw, ph: the part of the measured page these pixels show, as fractions of it. */
    fun clean(argb: IntArray, w: Int, h: Int, p: Paper, left: Float, top: Float, pw: Float, ph: Float) {
        for (y in 0 until h) {
            val gy = maxOf(0f, minOf(CELL - 1.001f, (top + ph * (y + .5f) / h) * CELL - .5f)); val iy = gy.toInt(); val fy = gy - iy
            for (x in 0 until w) {
                val gx = maxOf(0f, minOf(CELL - 1.001f, (left + pw * (x + .5f) / w) * CELL - .5f)); val ix = gx.toInt(); val fx = gx - ix; val k = iy * CELL + ix
                val paper = (p.level[k] * (1 - fx) + p.level[k + 1] * fx) * (1 - fy) + (p.level[k + CELL] * (1 - fx) + p.level[k + CELL + 1] * fx) * fy
                val v = (lum(argb[y * w + x]) / paper - .18f) / (.86f - .18f); val g = if (v <= 0) 0 else if (v >= 1) 255 else (v * 255).toInt(); argb[y * w + x] = (0xff000000L or (g * 0x010101).toLong()).toInt()
            }
        }
    }
}
