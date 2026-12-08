package dev.fit3.home.map

import org.junit.Assert.*
import org.junit.Test

class MapConfigMergeTest {
    @Test fun independentChangesMergeWithoutLosingBandSpeed() {
        val base = MapCfg(30, 45, musicRouteOnly = true)
        val phone = base.copy(musicRouteOnly = false)
        val band = base.copy(screenTimeoutS = 60, speedTenthsKmh = 80)
        assertEquals(band.copy(musicRouteOnly = false), MapConfigMerge.merge(phone, band, base, MapConfigMerge.MUSIC))
    }
    @Test fun sameFieldConflictRequiresExplicitChoice() {
        val base = MapCfg(30)
        val phone = base.copy(screenTimeoutS = 60)
        val band = base.copy(screenTimeoutS = 120)
        val e = assertThrows(MapConfigMerge.Conflict::class.java) { MapConfigMerge.merge(phone, band, base, MapConfigMerge.TIMEOUT) }
        assertEquals(MapConfigMerge.TIMEOUT, e.field)
        assertEquals(phone, MapConfigMerge.merge(phone, band, base, MapConfigMerge.TIMEOUT, MapConfigMerge.TIMEOUT))
        assertEquals(band, MapConfigMerge.merge(phone, band, base, 0))
    }
}
