package dev.fit3.home.map

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * The map app's settings file on the band, [PATH]: a 14-byte record, little endian. "MCF1", u16 screen timeout in seconds, u16 estimated speed in tenths of km/h, u16 mode, u16 stride in cm and u16 route-only-while-music flag.
 * 0 = the screen stays on while the map is open; otherwise it may switch off that many seconds after the last touch (a wrist raise wakes it).
 * The band re-reads the file every 3 seconds, so a change takes effect without reopening the app.
 */
data class MapCfg(val screenTimeoutS: Int, val speedTenthsKmh: Int = DEFAULT_SPEED, val offlineMode: Int = MODE_TIME, val strideCm: Int = DEFAULT_STRIDE, val musicRouteOnly: Boolean = true) {
    fun encode(): ByteArray {
        require(screenTimeoutS in 0..MAX_S) { "timeout" }
        require(speedTenthsKmh in 1..MAX_SPEED) { "speed" }
        require(offlineMode in MODE_TIME..MODE_STEPS) { "mode" }
        require(strideCm in MIN_STRIDE..MAX_STRIDE) { "stride" }
        return ByteBuffer.allocate(SIZE).order(ByteOrder.LITTLE_ENDIAN).put(MAGIC).putShort(screenTimeoutS.toShort()).putShort(speedTenthsKmh.toShort()).putShort(offlineMode.toShort()).putShort(strideCm.toShort()).putShort(if (musicRouteOnly) 1 else 0).array()
    }

    companion object {
        const val PATH = "/user/mapcfg.bin"
        const val SIZE = 14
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
        /** Clamp a stored speed to the range offered by the slider. */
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
            if (data.size != SIZE || !data.copyOf(4).contentEquals(MAGIC)) return null
            val s = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(4).toInt() and 0xFFFF
            val speed = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(6).toInt() and 0xFFFF
            val mode = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(8).toInt() and 0xFFFF
            val stride = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(10).toInt() and 0xFFFF
            val musicRouteOnly = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).getShort(12).toInt() and 0xFFFF
            return if (musicRouteOnly in 0..1 && s <= MAX_S && speed in 1..MAX_SPEED && mode in MODE_TIME..MODE_STEPS && stride in MIN_STRIDE..MAX_STRIDE)
                MapCfg(s, speed, mode, stride, musicRouteOnly == 1) else null
        }
    }
}
