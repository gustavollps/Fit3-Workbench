package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BandTileCapabilityTest {
    private val nonce = "0123456789abcdef0123456789abcdef"
    private val original = listOf(0, 0xfe, 0xfe, 0xfe, 0xfe)
    private fun response(n: String = nonce, mask: String = "1e") = "TC1 $n $mask\n".toByteArray()

    @Test fun checksNonceAndEveryFeature() {
        assertTrue(BandTileCapability.verify(original, nonce, response()))
        assertFalse(BandTileCapability.verify(original, nonce, response("1123456789abcdef0123456789abcdef")))
        assertFalse(BandTileCapability.verify(original, nonce, response(mask = "1c")))
        assertFalse(BandTileCapability.verify(original, nonce, response(mask = "00")))
        assertFalse(BandTileCapability.verify(original, nonce, null))
        assertFalse(BandTileCapability.verify(original, nonce, response() + 0))
        assertFalse(BandTileCapability.verify(listOf(0xfe, 1, 2, 3, 4), nonce, response()))
        assertFalse(BandTileCapability.verify(original, nonce.uppercase(), response()))
    }
}
