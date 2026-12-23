package dev.fit3.home

/**
 * Fast Home controls commands over BLE (docs/ble-reserved-seq-probe.md). The band sends a service-7 reply with the reserved
 * seq_id [RESERVED_SEQ] and the ASCII text `F3C1:<ii>:<dd>`: F3C1 = magic + version, `ii` = command id (2 uppercase hex
 * digits, wraps, a restarted band may reuse ids), `dd` = device 1..24 (two decimal digits). Exactly 10 bytes.
 * Pure: the clock (arrival time, ms) is injected, so it is host-tested.
 */
class BleCommands(private val clock: () -> Long) {
    class Parsed(val id: Int, val device: Int, val arrivedAt: Long)
    /** A `F3C2:<ii>:<text>` frame: the text of a command the other band apps used to send as a notification reply (GPS ON, PHOTO, ...). */
    class ParsedText(val id: Int, val text: String)

    /** [device] is the Home controls device (1..24), or 0 for a text frame whose text is [text]. */
    private class Seen(val id: Int, val device: Int, val at: Long, val text: String? = null)
    private val ring = ArrayDeque<Seen>()
    /** Reserved-seq frames that were not a valid command, and valid ones dropped as repeats. */
    @Volatile var ignored = 0; private set
    @Volatile var duplicates = 0; private set

    /**
     * Validates [text] and applies the dedupe. Returns the command to execute, or null when the text is malformed (counted as
     * ignored) or repeats the same id+device within [DEDUPE_MS] of its previous arrival (counted as a duplicate).
     * The ring keeps the last [RING] accepted ids.
     */
    @Synchronized fun accept(text: String): Parsed? {
        val p = parse(text)
        if (p == null) { ignored++; return null }
        val now = clock()
        if (ring.any { it.id == p.id && it.device == p.device && now - it.at in 0 until DEDUPE_MS }) { duplicates++; return null }
        ring.addLast(Seen(p.id, p.device, now))
        while (ring.size > RING) ring.removeFirst()
        return Parsed(p.id, p.device, now)
    }

    /** Like [accept] for a text frame: null when malformed (ignored) or a repeat of the same id and text within [DEDUPE_MS] (duplicate). */
    @Synchronized fun acceptText(text: String): ParsedText? {
        val p = parseText(text)
        if (p == null) { ignored++; return null }
        val now = clock()
        if (ring.any { it.device == 0 && it.id == p.id && it.text == p.text && now - it.at in 0 until DEDUPE_MS }) { duplicates++; return null }
        ring.addLast(Seen(p.id, 0, now, p.text))
        while (ring.size > RING) ring.removeFirst()
        return p
    }

    companion object {
        const val TEXT_TAG = "F3C2"
        const val TEXT_MAX = 64

        /** Pure syntax check of `F3C2:<ii>:<text>`: id two uppercase hex digits, text 1..[TEXT_MAX] printable ASCII bytes. */
        fun parseText(frame: String): ParsedText? {
            if (frame.length < 9 || frame.length > 8 + TEXT_MAX || !frame.startsWith("$TEXT_TAG:") || frame[7] != ':') return null
            val id = frame.substring(5, 7)
            if (!id.all { it in '0'..'9' || it in 'A'..'F' }) return null
            val text = frame.substring(8)
            if (!text.all { it in ' '..'~' }) return null
            return ParsedText(id.toInt(16), text)
        }
        const val RESERVED_SEQ = 0xFFFFFFFEL
        const val TAG = "F3C1"
        const val DEDUPE_MS = 15_000L
        const val RING = 16
        const val LENGTH = 10

        /** Pure syntax check; [Parsed.arrivedAt] is 0 here. */
        fun parse(text: String): Parsed? {
            if (text.length != LENGTH || !text.startsWith("$TAG:") || text[7] != ':') return null
            val id = text.substring(5, 7)
            if (!id.all { it in '0'..'9' || it in 'A'..'F' }) return null
            val dd = text.substring(8, 10)
            if (!dd.all { it in '0'..'9' }) return null
            val device = dd.toInt()
            if (device !in 1..24) return null
            return Parsed(id.toInt(16), device, 0L)
        }
    }
}
