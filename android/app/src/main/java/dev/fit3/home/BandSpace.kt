package dev.fit3.home

/**
 * The band's free space as measured on the band and saved in /user/space.txt (docs/space-probe.md): by the resident Music engine thread in the background (about every 5 minutes while it is idle, rewritten only when the figures move by 64 KiB or more) and by the "Space probe" app when it is opened:
 * `SP1 <part>\nuser <free> <total>\nnand <free> <total>\n` (an apps line is accepted but no longer written), bytes in decimal, -1 = no such device. The companion only reads that file ([BandStorage.check]);
 * the numbers are the firmware's own yaffs estimate (after its reserved blocks) from the last background check or probe opening; the file has no clock (no RTC is known), so its age is not shown.
 */
object BandSpace {
    const val PATH = "/user/space.txt"
    const val MAX = 256   // the file itself is at most 128 bytes
    /** A device is shown red above this share used. */
    const val FULL = 0.90
    private const val MIB = 1024L * 1024

    data class Device(val free: Long, val total: Long) {
        val used get() = total - free
        /** 0..1 */
        val fraction get() = if (total > 0) (used.toDouble() / total).coerceIn(0.0, 1.0) else 0.0
        val full get() = fraction > FULL
    }
    /** [part] is the raw part-type byte (1 = a 256 MB part with a separate /user device). A device the band does not have is null. */
    data class Measure(val part: Int, val user: Device?, val nand: Device?)

    /** The measurement in [data], or null for no file or anything that is not exactly the format above (a damaged file is never half trusted). */
    fun parse(data: ByteArray?): Measure? {
        if (data == null || data.size > MAX || data.any { it < 0x0a || it > 0x7e }) return null
        val lines = String(data, Charsets.US_ASCII).trimEnd('\n').split('\n')
        if (lines.size != 3 && lines.size != 4) return null
        if (lines.size == 4) { val a = lines[3].split(' '); if (a.size != 3 || a[0] != "apps" || a[1].toLongOrNull()?.let { it >= 0 } != true || a[2].toIntOrNull()?.let { it in 0..16 } != true) return null }
        val head = lines[0].split(' ')
        if (head.size != 2 || head[0] != "SP1") return null
        val part = head[1].toIntOrNull()?.takeIf { it in 0..255 } ?: return null
        fun device(line: String, tag: String): Device? {          // null = malformed; the NoDevice marker = the band has no such device
            val p = line.split(' ')
            if (p.size != 3 || p[0] != tag) return null
            val f = p[1].toLongOrNull() ?: return null; val t = p[2].toLongOrNull() ?: return null
            if (f == -1L && t == -1L) return NoDevice
            if (f < 0 || t <= 0 || f > t) return null
            return Device(f, t)
        }
        val u = device(lines[1], "user"); val n = device(lines[2], "nand")
        if (u === null || n === null) return null
        return Measure(part, u.takeIf { it !== NoDevice }, n.takeIf { it !== NoDevice })
    }
    private val NoDevice = Device(-1, -1)

    enum class Level { OK, FULL }
    fun level(fraction: Double) = if (fraction > FULL) Level.FULL else Level.OK

    /** "99.4 MiB": MiB with one decimal from 1 MiB up, else "19.2 KB" or "512 B". Truncated, not rounded, like the Space probe's own screen (104282240 B is 99.4 there too). */
    fun size(bytes: Long): String = when {
        bytes >= MIB -> "${bytes * 10 / MIB / 10}.${bytes * 10 / MIB % 10} MiB"
        bytes >= 1024 -> "${bytes * 10 / 1024 / 10}.${bytes * 10 / 1024 % 10} KB"
        else -> "$bytes B"
    }
    /** One decimal, truncated like the band's screen (10170160 of 127967232 used is 92.0%, not 92.1%). */
    fun percent(fraction: Double): String { val t = (fraction * 1000 + 1e-9).toInt(); return "${t / 10}.${t % 10}%" }
}
