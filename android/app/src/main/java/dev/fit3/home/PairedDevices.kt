package dev.fit3.home

import java.util.Locale

/** A Bluetooth device as the picker sees it. Plain data: the Android classes are mapped to this in MusicTab. */
data class BtDevice(val name: String?, val address: String, val deviceClass: Int? = null)

/** One line of the picker. [audio] is true for headphone-like devices; [selected] marks the saved choice. */
data class DeviceRow(val title: String, val address: String, val audio: Boolean, val selected: Boolean)

/** Pure logic of the headphone picker (no Android framework): address checks, audio filter, sort and display rows. */
object PairedDevices {
    private val addressPattern = Regex("(?i)^(r:)?[0-9a-f]{2}(:[0-9a-f]{2}){5}$")

    /** Class-of-device values (BluetoothClass.Device.*) accepted as headphones: major class AUDIO_VIDEO (0x0400) minus car, video and camera kinds. */
    const val MAJOR_AUDIO_VIDEO = 0x0400
    private const val MAJOR_MASK = 0x1F00
    private val audioKinds = setOf(0x0400, 0x0404, 0x0408, 0x0414, 0x0418, 0x041C, 0x0428)

    fun isValidAddress(text: String) = addressPattern.matches(text.trim())

    /** The trimmed address with hexadecimal digits in upper case and a lower-case `r:` prefix, or null if it is not an address. */
    fun normalize(text: String): String? {
        val t = text.trim()
        if (!isValidAddress(t)) return null
        val hasPrefix = t.startsWith("r:", ignoreCase = true)
        return (if (hasPrefix) "r:" else "") + t.removePrefix("r:").removePrefix("R:").uppercase(Locale.ROOT)
    }

    fun isAudio(d: BtDevice): Boolean {
        val c = d.deviceClass ?: return false
        return (c and MAJOR_MASK) == MAJOR_AUDIO_VIDEO && c in audioKinds
    }

    /**
     * Rows for the picker: invalid addresses dropped, one row per address, audio devices only unless [showAll],
     * audio first then by name (case-insensitive), nameless devices shown as "Unknown device" and only when [showAll]
     * or audio; equal names get " (2)", " (3)" so the user can tell them apart without seeing addresses.
     */
    fun rows(devices: List<BtDevice>, showAll: Boolean, selectedAddress: String?): List<DeviceRow> {
        val selected = selectedAddress?.let { normalize(it) }
        val seen = HashSet<String>()
        val unique = devices.mapNotNull { d -> normalize(d.address)?.let { d to it } }.filter { seen.add(it.second) }
        val kept = unique.filter { (d, _) -> showAll || isAudio(d) }
        val sorted = kept.sortedWith(compareBy({ !isAudio(it.first) }, { label(it.first).lowercase(Locale.ROOT) }, { it.second }))
        val count = HashMap<String, Int>()
        return sorted.map { (d, addr) ->
            val base = label(d)
            val n = count.merge(base.lowercase(Locale.ROOT), 1, Int::plus)!!
            DeviceRow(if (n == 1) base else "$base ($n)", addr, isAudio(d), addr == selected)
        }
    }

    private fun label(d: BtDevice) = d.name?.trim()?.takeIf { it.isNotEmpty() } ?: "Unknown device"

    /** What the "selected earphones" line says. The address is only shown in the manual section. */
    fun selectedLabel(address: String?, savedName: String?): String {
        val a = address?.let { normalize(it) } ?: return "No earphones selected yet."
        val n = savedName?.trim().orEmpty()
        return if (n.isNotEmpty()) n else "Earphones entered by address"
    }
}
