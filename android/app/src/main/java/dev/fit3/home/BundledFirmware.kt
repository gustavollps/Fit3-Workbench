package dev.fit3.home

import java.io.File
import java.io.IOException
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.security.MessageDigest

/** Copies only catalogued release assets into private storage. Call on a worker thread.
 * This checks exact bytes; [FirmwarePackage] still checks the complete container before use.
 */
object BundledFirmware {
    val FILES = setOf("stock-aza3.bin", "out-music-native-3.bin")

    @Synchronized
    fun stage(entry: FirmwareCatalog.Entry, directory: File, openAsset: (String) -> InputStream?,
              maxBytes: Long = FirmwarePackage.MAX_SIZE): File? {
        require(entry.file in FILES) { "Firmware is not a bundled release package" }
        require(maxBytes > 0) { "Invalid firmware size limit" }
        if (!directory.isDirectory && !directory.mkdirs()) throw IOException("Could not create firmware storage")
        val target = File(directory, entry.file)
        if (matches(target, entry, maxBytes)) return target
        val input = openAsset("firmware/${entry.file}") ?: return null
        input.use { source ->
            val temporary = File.createTempFile("firmware-", ".tmp", directory)
            try {
                temporary.outputStream().use { output ->
                    val buffer = ByteArray(64 * 1024)
                    var size = 0L
                    while (true) {
                        val count = source.read(buffer)
                        if (count < 0) break
                        size += count
                        if (size > maxBytes) throw IOException("Bundled firmware exceeds the size limit")
                        output.write(buffer, 0, count)
                    }
                }
                if (!matches(temporary, entry, maxBytes)) throw IOException("Bundled firmware size or SHA-256 does not match the catalog")
                // A failed copy or check leaves the previous file untouched. Same-directory rename is atomic.
                Files.move(temporary.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
                return target
            } finally {
                temporary.delete()
            }
        }
    }

    private fun matches(file: File, entry: FirmwareCatalog.Entry, maxBytes: Long): Boolean {
        if (!file.isFile || file.length() !in 1..maxBytes || (entry.size > 0 && file.length() != entry.size.toLong())) return false
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { source ->
            val buffer = ByteArray(64 * 1024)
            var size = 0L
            while (true) {
                val count = source.read(buffer)
                if (count < 0) break
                size += count
                if (size > maxBytes) return false
                digest.update(buffer, 0, count)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) } == entry.sha256
    }
}
