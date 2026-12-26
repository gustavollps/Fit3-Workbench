package dev.fit3.home

import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The BLE listener rule (docs/ble-reserved-seq-probe.md, "Rule: the listener writes nothing"): the app never writes a CCCD, a
 * characteristic or an MTU request on the band's GATT. A CCCD write raced Samsung Accessory's peer discovery and made the band
 * drop the Galaxy Wearable link every ~12 s.
 */
class BleListenPassiveTest {
    private fun code() = java.io.File("src/main/java").walkTopDown().filter { it.extension == "kt" || it.extension == "java" }
        .flatMap { f -> f.readLines().mapIndexed { i, l -> "${f.name}:${i + 1}" to l } }
        .filter { (_, l) -> l.trimStart().let { !it.startsWith("*") && !it.startsWith("//") && !it.startsWith("/**") } }
        .map { (at, l) -> at to l.substringBefore("//") }.toList()
    private fun uses(forbidden: Regex) = code().filter { (_, l) -> forbidden.containsMatchIn(l) }.map { it.first }

    @Test fun appNeverWritesToTheBandOverGatt() {
        val bad = uses(Regex("""\b(writeDescriptor|writeCharacteristic|requestMtu|ENABLE_NOTIFICATION_VALUE|ENABLE_INDICATION_VALUE)\b"""))
        assertTrue("GATT writes to the band are forbidden (docs/ble-reserved-seq-probe.md): $bad", bad.isEmpty())
    }

    /** Calls that change or end the link the phone shares with Galaxy Wearable: bonding, link parameters, turning notifications or Bluetooth off, a GATT server. */
    @Test fun appNeverChangesTheSharedLink() {
        val bad = uses(Regex("""\b(DISABLE_NOTIFICATION_VALUE|beginReliableWrite|executeReliableWrite|requestConnectionPriority|setPreferredPhy|createBond|removeBond|openGattServer|ACTION_REQUEST_DISABLE)\b|setCharacteristicNotification\([^)]*false|[aA]dapter\??\.disable\("""))
        assertTrue("These calls can drop the Galaxy Wearable link: $bad", bad.isEmpty())
    }

    /** One GATT client only: the passive listener. */
    @Test fun onlyTheListenerOpensAGatt() {
        assertTrue(code().filter { (_, l) -> Regex("""\bconnectGatt\(""").containsMatchIn(l) }.map { it.first.substringBefore(':') } == listOf("BleListenProbe.kt"))
    }
}
