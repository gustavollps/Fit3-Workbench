package dev.fit3.home

import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.ByteArrayInputStream
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.security.MessageDigest

class BundledFirmwareTest {
    @get:Rule val temporary = TemporaryFolder()
    private val bytes = ByteArray(32) { it.toByte() }
    private fun hash(data: ByteArray) = MessageDigest.getInstance("SHA-256").digest(data).joinToString("") { "%02x".format(it) }
    private fun entry() = FirmwareCatalog.ENTRIES.first { it.file in BundledFirmware.FILES }.copy(size = bytes.size, sha256 = hash(bytes))
    private fun assertNoTemps(directory: File) = assertTrue(directory.listFiles().orEmpty().none { it.name.endsWith(".tmp") })

    @Test fun everyBundledFileIsCatalogued() {
        val catalogued = FirmwareCatalog.ENTRIES.map { it.file }
        assertTrue("Bundled firmware missing from the catalogue", catalogued.containsAll(BundledFirmware.FILES))
    }

    @Test fun exactAssetCopiedAndValidCacheReusedWithoutOpeningAsset() {
        val directory = temporary.newFolder()
        val e = entry()
        val file = BundledFirmware.stage(e, directory, { path ->
            assertEquals("firmware/${e.file}", path)
            bytes.inputStream()
        })!!
        assertArrayEquals(bytes, file.readBytes())
        assertEquals(file, BundledFirmware.stage(e, directory, { error("Valid cache must not open an asset") }))
        assertNoTemps(directory)
    }

    @Test fun missingAssetReturnsNullAndDoesNotCreateAnEmptyFirmware() {
        val directory = temporary.newFolder()
        assertNull(BundledFirmware.stage(entry(), directory, { null }))
        assertTrue(directory.listFiles().orEmpty().isEmpty())
    }

    @Test fun damagedCacheIsReplacedByExactAsset() {
        val directory = temporary.newFolder()
        val target = File(directory, entry().file).apply { writeBytes(bytes.copyOf().also { it[7] = 99 }) }
        assertEquals(target, BundledFirmware.stage(entry(), directory, { bytes.inputStream() }))
        assertArrayEquals(bytes, target.readBytes())
        assertNoTemps(directory)
    }

    @Test fun tamperedTruncatedAndWrongHashAssetsAreRejectedWithoutReplacingOldFile() {
        for (bad in listOf(bytes.copyOf().also { it[7] = 99 }, bytes.copyOf(3), ByteArray(bytes.size) { 42 })) {
            val directory = temporary.newFolder()
            val old = "previous package".toByteArray()
            val target = File(directory, entry().file).apply { writeBytes(old) }
            assertThrows(IOException::class.java) { BundledFirmware.stage(entry(), directory, { bad.inputStream() }) }
            assertArrayEquals(old, target.readBytes())
            assertNoTemps(directory)
        }
    }

    @Test fun stockWithUnknownSizeStillRequiresPinnedHash() {
        val directory = temporary.newFolder()
        val e = FirmwareCatalog.ENTRIES.last { it.file in BundledFirmware.FILES }.copy(size = 0, sha256 = hash(bytes))
        assertThrows(IOException::class.java) { BundledFirmware.stage(e, directory, { ByteArray(bytes.size).inputStream() }) }
        assertFalse(File(directory, e.file).exists())
        assertArrayEquals(bytes, BundledFirmware.stage(e, directory, { bytes.inputStream() })!!.readBytes())
        assertNoTemps(directory)
    }

    @Test fun oversizedAssetIsBoundedAndTemporaryFileIsRemoved() {
        val directory = temporary.newFolder()
        assertThrows(IOException::class.java) {
            BundledFirmware.stage(entry(), directory, { ByteArray(65).inputStream() }, maxBytes = 64)
        }
        assertTrue(directory.listFiles().orEmpty().isEmpty())
    }

    @Test fun interruptedReadClosesInputAndPreservesExistingFile() {
        val directory = temporary.newFolder()
        val target = File(directory, entry().file).apply { writeText("old") }
        var closed = false
        val broken = object : InputStream() {
            override fun read(): Int = throw IOException("interrupted")
            override fun close() { closed = true }
        }
        assertThrows(IOException::class.java) { BundledFirmware.stage(entry(), directory, { broken }) }
        assertTrue(closed)
        assertEquals("old", target.readText())
        assertNoTemps(directory)
    }

    @Test fun unexpectedNamesCannotReadAssetsOrEscapeDestination() {
        val directory = temporary.newFolder()
        for (name in listOf("../stock-aza3.bin", "out-ring-pin-left8.bin", "/tmp/stock-aza3.bin")) {
            assertThrows(IllegalArgumentException::class.java) {
                BundledFirmware.stage(entry().copy(file = name), directory, { error("Must not open an unexpected filename") })
            }
        }
        assertTrue(directory.listFiles().orEmpty().isEmpty())
    }
}
