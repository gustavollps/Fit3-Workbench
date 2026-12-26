// SPDX-License-Identifier: Apache-2.0
package dev.fit3.home

import java.io.ByteArrayOutputStream
import java.io.IOException
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream
import org.junit.Assert.*
import org.junit.Test

class ReaderExtractTest {
    private fun zip(vararg f: Pair<String, String>): ByteArray {
        val o = ByteArrayOutputStream()
        ZipOutputStream(o).use { z -> for ((n, c) in f) { z.putNextEntry(ZipEntry(n)); z.write(c.toByteArray()); z.closeEntry() } }
        return o.toByteArray()
    }

    @Test fun plainText() = assertEquals("a\nb  c", ReaderExtract.text("x.txt", "a\r\nb\tc".toByteArray()))

    @Test fun html() {
        val t = ReaderExtract.text("x.html", "<html><body><h1>Title</h1><p>One &amp; two</p><script>var a=1</script></body></html>".toByteArray())
        assertTrue(t, t.contains("Title")); assertTrue(t, t.contains("One & two")); assertFalse(t, t.contains("var a"))
    }

    @Test fun docx() {
        val x = "<w:document><w:body><w:p><w:r><w:t>Hello</w:t></w:r></w:p><w:p><w:r><w:t>World</w:t></w:r></w:p></w:body></w:document>"
        val t = ReaderExtract.text("x.docx", zip("word/document.xml" to x))
        assertEquals("HelloWorld".length + 1, t.trim().length); assertTrue(t.contains("Hello\nWorld"))
    }

    /** A deleted paragraph mark is a self-closing w:del: it must not swallow the text up to the next real deletion. */
    @Test fun docxTrackedChangesKeepTheText() {
        val x = "<w:document><w:body><w:p><w:pPr><w:rPr><w:del w:id=\"1\" w:author=\"A\"/></w:rPr></w:pPr><w:r><w:t>Keep</w:t></w:r></w:p>" +
            "<w:p><w:del w:id=\"2\"><w:r><w:delText>Gone</w:delText></w:r></w:del><w:r><w:t>Stay</w:t></w:r></w:p></w:body></w:document>"
        assertEquals("Keep\nStay", ReaderExtract.text("x.docx", zip("word/document.xml" to x)).trim())
    }

    @Test fun epubFollowsTheSpine() {
        val t = ReaderExtract.text("b.epub", zip(
            "META-INF/container.xml" to "<container><rootfiles><rootfile full-path=\"OEBPS/content.opf\"/></rootfiles></container>",
            "OEBPS/content.opf" to "<package><manifest><item id=\"a\" href=\"a.xhtml\"/><item id=\"b\" href=\"b.xhtml\"/></manifest><spine><itemref idref=\"b\"/><itemref idref=\"a\"/></spine></package>",
            "OEBPS/a.xhtml" to "<html><body><p>First</p></body></html>",
            "OEBPS/b.xhtml" to "<html><body><p>Second</p></body></html>"))
        assertTrue(t.indexOf("Second") in 0 until t.indexOf("First"))
    }

    @Test fun xlsxUsesSharedStrings() {
        val t = ReaderExtract.text("s.xlsx", zip(
            "xl/workbook.xml" to "<workbook/>",
            "xl/sharedStrings.xml" to "<sst><si><t>Name</t></si><si><t>Age</t></si></sst>",
            "xl/worksheets/sheet1.xml" to "<worksheet><sheetData><row><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\" t=\"s\"><v>1</v></c></row><row><c r=\"A2\"><v>7</v></c></row></sheetData></worksheet>"))
        assertTrue(t, t.contains("Name | Age")); assertTrue(t, t.contains("7"))
    }

    @Test fun unsupportedFilesAreRefused() {
        for ((n, b) in listOf("a.rtf" to "{\\rtf1 hi}".toByteArray(), "a.bin" to byteArrayOf(65, 0, 66, 0), "a.doc" to byteArrayOf(0xD0.toByte(), 0xCF.toByte(), 0x11, 0xE0.toByte()), "a.zip" to zip("x.txt" to "hi"))) {
            try { ReaderExtract.text(n, b); fail(n) } catch (e: IOException) { }
        }
    }

    @Test fun detectsPdf() { assertTrue(ReaderExtract.isPdf("%PDF-1.7 ...".toByteArray())); assertFalse(ReaderExtract.isPdf("hello".toByteArray())) }
}
