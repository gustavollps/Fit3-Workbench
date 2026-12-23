package dev.fit3.home

import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * The BLE listener rule (docs/ble-reserved-seq-probe.md, "Rule: the listener writes nothing"): the app never writes a CCCD, a
 * characteristic or an MTU request on the band's GATT. A CCCD write raced Samsung Accessory's peer discovery and made the band
 * drop the Galaxy Wearable link every ~12 s.
 */
class BleListenPassiveTest {
    @Test fun appNeverWritesToTheBandOverGatt() {
        val forbidden = Regex("""\b(writeDescriptor|writeCharacteristic|requestMtu|ENABLE_NOTIFICATION_VALUE|ENABLE_INDICATION_VALUE)\b""")
        val code = java.io.File("src/main/java").walkTopDown().filter { it.extension == "kt" || it.extension == "java" }
            .flatMap { f -> f.readLines().mapIndexed { i, l -> "${f.name}:${i + 1}" to l } }
            .filter { (_, l) -> l.trimStart().let { !it.startsWith("*") && !it.startsWith("//") && !it.startsWith("/**") } }
        val bad = code.filter { (_, l) -> forbidden.containsMatchIn(l.substringBefore("//")) }.map { it.first }.toList()
        assertTrue("GATT writes to the band are forbidden (docs/ble-reserved-seq-probe.md): $bad", bad.isEmpty())
    }
}
