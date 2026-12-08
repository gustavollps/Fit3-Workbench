package dev.fit3.home

import java.security.SecureRandom

/** A nonce proves this response was generated for this request by the running firmware. */
object BandTileCapability {
    private const val ORIGINAL = 0xFE
    private val random = SecureRandom()

    internal fun verify(slots: List<Int>, nonce: String, response: ByteArray?): Boolean {
        if (nonce.length != 32 || nonce.any { it !in '0'..'9' && it !in 'a'..'f' }) return false
        val text = response?.toString(Charsets.US_ASCII) ?: return false
        val match = Regex("TC1 ([0-9a-f]{32}) ([0-9a-f]{2})\\n").matchEntire(text) ?: return false
        if (match.groupValues[1] != nonce) return false
        val features = match.groupValues[2].toInt(16)
        return slots.withIndex().all { (index, choice) -> choice != ORIGINAL || (index in 1..4 && features and (1 shl index) != 0) }
    }

    /** Called on the same serialized file-service session immediately before config write. */
    fun requireFor(files: BandFiles, slots: List<Int>) {
        if (ORIGINAL !in slots) return
        val bytes = ByteArray(16).also(random::nextBytes)
        val nonce = bytes.joinToString("") { "%02x".format(it.toInt() and 0xff) }
        val response = files.read("/user/tilecap/$nonce", 40)
        if (!verify(slots, nonce, response)) throw BandFiles.BandException("Original tiles are not supported by the running band firmware. This selection was not saved.")
    }
}
