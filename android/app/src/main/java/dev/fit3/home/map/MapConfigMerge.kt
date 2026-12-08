package dev.fit3.home.map

/** Merge independently edited settings; a same-field edit on both devices needs a choice. */
object MapConfigMerge {
    const val TIMEOUT = 1
    const val SPEED = 2
    const val MODE = 4
    const val STRIDE = 8
    const val MUSIC = 16
    fun merge(phone: MapCfg, band: MapCfg, base: MapCfg?, dirty: Int, preferPhone: Int = 0): MapCfg {
        fun <T> pick(bit: Int, p: T, b: T, old: T?): T {
            if (dirty and bit == 0) return b
            if (preferPhone and bit == 0 && old != null && b != old && b != p) throw Conflict(bit)
            return p
        }
        return MapCfg(pick(TIMEOUT, phone.screenTimeoutS, band.screenTimeoutS, base?.screenTimeoutS),
            pick(SPEED, phone.speedTenthsKmh, band.speedTenthsKmh, base?.speedTenthsKmh),
            pick(MODE, phone.offlineMode, band.offlineMode, base?.offlineMode),
            pick(STRIDE, phone.strideCm, band.strideCm, base?.strideCm),
            pick(MUSIC, phone.musicRouteOnly, band.musicRouteOnly, base?.musicRouteOnly))
    }
    class Conflict(val field: Int) : IllegalStateException("Map setting changed on both phone and band")
}
