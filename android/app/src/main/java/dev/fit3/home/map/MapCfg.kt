package dev.fit3.home.map

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * The map app's settings file on the band, [PATH]: 8-byte legacy, 12-byte, 14-byte, 20-byte or 22-byte current record (layout: docs/map-formats.md, "Settings"), little endian. "MCF1", u16 screen timeout in seconds, u16 estimated speed in tenths of km/h (0 means the legacy default of 4.5 km/h).
 * 0 = the screen stays on while the map is open; otherwise it may switch off that many seconds after the last touch (a wrist raise wakes it).
 * The band re-reads the file every 3 seconds, so a change takes effect without reopening the app.
 */
data class MapCfg(val screenTimeoutS: Int, val speedTenthsKmh: Int = DEFAULT_SPEED, val offlineMode: Int = MODE_TIME, val strideCm: Int = DEFAULT_STRIDE, val musicRouteOnly: Boolean = true,
               val alertPct: Int = DEFAULT_ALERT_PCT, val alertS: Int = DEFAULT_ALERT_S, val vibrate: Boolean = true, val repeatLaps: Boolean = true,
               /** Step alerts every this many metres along the route; 0 = every [alertPct] percent. */ val alertM: Int = 0,
               /** The band's Pace tab shows min/km: written by the band, kept by the companion. */ val paceView: Boolean = false) {
    fun encode(): ByteArray {
        require(screenTimeoutS in 0..MAX_S) { "timeout" }
        require(speedTenthsKmh in 1..MAX_SPEED) { "speed" }
        require(offlineMode in MODE_TIME..MODE_STEPS) { "mode" }
        require(strideCm in MIN_STRIDE..MAX_STRIDE) { "stride" }
        require(alertPct in 0..MAX_ALERT_PCT) { "alertPct" }
        require(alertS in MIN_ALERT_S..MAX_ALERT_S) { "alertS" }
        require(alertM == 0 || alertM in MIN_ALERT_M..MAX_ALERT_M) { "alertM" }
        return ByteBuffer.allocate(SIZE).order(ByteOrder.LITTLE_ENDIAN).put(MAGIC).putShort(screenTimeoutS.toShort()).putShort(speedTenthsKmh.toShort()).putShort(offlineMode.toShort()).putShort(strideCm.toShort()).putShort(if (musicRouteOnly) 1 else 0)
            .putShort(alertPct.toShort()).putShort(alertS.toShort()).putShort(((if (vibrate) FLAG_VIBRATE else 0) or (if (repeatLaps) FLAG_LAPS else 0) or (if (paceView) FLAG_PACE else 0)).toShort()).putShort(alertM.toShort()).array()
    }

    companion object {
        const val PATH = "${dev.fit3.home.MapSlots.DIR}/mapcfg.bin"
        const val LEGACY_SIZE = 8
        const val OFFLINE_SIZE = 12
        const val MUSIC_SIZE = 14
        const val ALERT_SIZE = 20
        const val SIZE = 22
        const val DEFAULT_ALERT_PCT = 25
        const val MAX_ALERT_PCT = 50
        const val DEFAULT_ALERT_S = 5
        const val MIN_ALERT_S = 1
        const val MAX_ALERT_S = 10
        const val FLAG_VIBRATE = 1
        const val FLAG_LAPS = 2
        const val FLAG_PACE = 4
        const val MIN_ALERT_M = 50
        const val MAX_ALERT_M = 50000
        /** The metre choices of "Alert every" (within MIN_ALERT_M..MAX_ALERT_M). */
        val ALERT_M_CHOICES = intArrayOf(100, 200, 250, 500, 1000, 2000, 5000)
        /** The choices of "Alert every", in percent of the route: 0 = off. */
        val ALERT_CHOICES = intArrayOf(0, 10, 20, 25, 33, 50)
        const val MODE_TIME = 0
        const val MODE_STEPS = 1
        const val DEFAULT_STRIDE = 75
        const val MIN_STRIDE = 20
        const val MAX_STRIDE = 200
        const val MAX_S = 3600
        const val DEFAULT_SPEED = 45
        const val MAX_SPEED = 1200
        const val MIN_SELECTABLE_SPEED = 30 // 3 km/h, or 20:00 min/km
        const val SPEED_SLIDER_MAX = 1000
        private const val SPEED_SLIDER_BREAK = 800
        private const val SPEED_BREAK = 400
        /** First 80% covers 3–40 km/h; the last 20% covers 40–120 km/h. */
        fun speedForProgress(progress: Int): Int {
            val p = progress.coerceIn(0, SPEED_SLIDER_MAX)
            return if (p <= SPEED_SLIDER_BREAK)
                MIN_SELECTABLE_SPEED + (p * (SPEED_BREAK - MIN_SELECTABLE_SPEED) + SPEED_SLIDER_BREAK / 2) / SPEED_SLIDER_BREAK
            else SPEED_BREAK + (p - SPEED_SLIDER_BREAK) * (MAX_SPEED - SPEED_BREAK) / (SPEED_SLIDER_MAX - SPEED_SLIDER_BREAK)
        }
        /** Legacy configurations below 3 km/h are valid on disk, but no longer selectable. */
        fun selectableSpeed(speed: Int) = speed.coerceIn(MIN_SELECTABLE_SPEED, MAX_SPEED)
        /** Closest slider position to the stored speed (wire precision is 0.1 km/h). */
        fun progressForSpeed(speed: Int): Int {
            val s = selectableSpeed(speed)
            return if (s <= SPEED_BREAK)
                ((s - MIN_SELECTABLE_SPEED) * SPEED_SLIDER_BREAK + (SPEED_BREAK - MIN_SELECTABLE_SPEED) / 2) / (SPEED_BREAK - MIN_SELECTABLE_SPEED)
            else SPEED_SLIDER_BREAK + ((s - SPEED_BREAK) * (SPEED_SLIDER_MAX - SPEED_SLIDER_BREAK) + (MAX_SPEED - SPEED_BREAK) / 2) / (MAX_SPEED - SPEED_BREAK)
        }
        /** Pace corresponding to a speed in tenths of km/h, rounded to a second. */
        fun paceSeconds(speedTenthsKmh: Int): Int {
            require(speedTenthsKmh in 1..MAX_SPEED) { "speed" }
            return (36000 + speedTenthsKmh / 2) / speedTenthsKmh
        }
        /** The choices of the Map tab: 0 = always on. */
        val CHOICES = intArrayOf(0, 15, 30, 60, 120, 300, 600)
        private val MAGIC = "MCF1".toByteArray(Charsets.ISO_8859_1)

        fun decode(data: ByteArray): MapCfg? {
            if ((data.size != SIZE && data.size != ALERT_SIZE && data.size != MUSIC_SIZE && data.size != OFFLINE_SIZE && data.size != LEGACY_SIZE) || !data.copyOf(4).contentEquals(MAGIC)) return null
            val s = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(4).toInt() and 0xFFFF
            val speed = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(6).toInt() and 0xFFFF
            val mode = if (data.size == LEGACY_SIZE) MODE_TIME else ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(8).toInt() and 0xFFFF
            val stride = if (data.size == LEGACY_SIZE) DEFAULT_STRIDE else ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(10).toInt() and 0xFFFF
            val musicRouteOnly = if (data.size >= MUSIC_SIZE) ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(12).toInt() and 0xFFFF else 1
            fun u16(off: Int, default: Int, size: Int = ALERT_SIZE) = if (data.size >= size) ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(off).toInt() and 0xFFFF else default
            val alertPct = u16(14, DEFAULT_ALERT_PCT)
            val alertS = u16(16, DEFAULT_ALERT_S)
            val flags = u16(18, FLAG_VIBRATE or FLAG_LAPS)
            val alertM = u16(20, 0, SIZE)
            return if (alertPct in 0..MAX_ALERT_PCT && alertS in MIN_ALERT_S..MAX_ALERT_S && flags in 0..7 && (alertM == 0 || alertM in MIN_ALERT_M..MAX_ALERT_M) && musicRouteOnly in 0..1 && s <= MAX_S && speed <= MAX_SPEED && mode in MODE_TIME..MODE_STEPS && stride in MIN_STRIDE..MAX_STRIDE)
                MapCfg(s, if (speed == 0) DEFAULT_SPEED else speed, mode, stride, musicRouteOnly == 1, alertPct, alertS, flags and FLAG_VIBRATE != 0, flags and FLAG_LAPS != 0, alertM, flags and FLAG_PACE != 0) else null
        }
    }
}
