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
    @Test fun alertFieldsMergeIndependently() {
        val base = MapCfg(30)
        val phone = base.copy(alertPct = 10, vibrate = false)
        val band = base.copy(alertS = 8, repeatLaps = false)
        val merged = MapConfigMerge.merge(phone, band, base, MapConfigMerge.ALERT_PCT or MapConfigMerge.VIBRATE)
        assertEquals(MapCfg(30, alertPct = 10, alertS = 8, vibrate = false, repeatLaps = false), merged)
        assertEquals(band, MapConfigMerge.merge(phone, band, base, 0))
    }
    @Test fun alertFieldConflictsReportTheirBit() {
        val base = MapCfg(30)
        val cases = listOf(
            Triple(MapConfigMerge.ALERT_PCT, base.copy(alertPct = 10), base.copy(alertPct = 50)),
            Triple(MapConfigMerge.ALERT_S, base.copy(alertS = 2), base.copy(alertS = 9)),
            Triple(MapConfigMerge.VIBRATE, base.copy(vibrate = false), base.copy(vibrate = true)),
            Triple(MapConfigMerge.LAPS, base.copy(repeatLaps = false), base.copy(repeatLaps = true)))
        for ((bit, p, b) in cases) {
            // Booleans only conflict against a base that differs from both sides.
            val old = if (bit == MapConfigMerge.VIBRATE || bit == MapConfigMerge.LAPS) null else base
            if (old == null) { assertEquals(p, MapConfigMerge.merge(p, b, base, bit)); continue }
            assertEquals(bit, assertThrows(MapConfigMerge.Conflict::class.java) { MapConfigMerge.merge(p, b, base, bit) }.field)
            assertEquals(p, MapConfigMerge.merge(p, b, base, bit, bit))
        }
    }
    @Test fun bandPaceEditSurvivesAStalePhoneAndALaterPhoneEditWins() {
        // The band's Pace tab wrote 6.2 km/h in min/km view; the phone still holds 4.5 km/h but did not change it.
        val base = MapCfg(30, 45)
        val band = base.copy(speedTenthsKmh = 62, offlineMode = MapCfg.MODE_STEPS, strideCm = 90, paceView = true)
        assertEquals(band, MapConfigMerge.merge(base, band, base, 0))
        // Other phone edits keep the band's pace, and the band-owned view is never the phone's to change.
        assertEquals(band.copy(alertM = 500), MapConfigMerge.merge(base.copy(alertM = 500), band, base, MapConfigMerge.ALERT_M))
        // A later phone speed edit (after the phone took the band's value as its base) wins.
        val phone = band.copy(speedTenthsKmh = 100, paceView = false)
        assertEquals(band.copy(speedTenthsKmh = 100), MapConfigMerge.merge(phone, band, band, MapConfigMerge.SPEED))
        // Both changed the speed since the last sync: an explicit choice.
        assertEquals(MapConfigMerge.SPEED, assertThrows(MapConfigMerge.Conflict::class.java) { MapConfigMerge.merge(base.copy(speedTenthsKmh = 100), band, base, MapConfigMerge.SPEED) }.field)
    }
    @Test fun alertMetresMergeIndependently() {
        val base = MapCfg(30)
        assertEquals(base.copy(alertM = 1000, alertS = 5), MapConfigMerge.merge(base.copy(alertM = 1000), base.copy(alertS = 5), base, MapConfigMerge.ALERT_M))
        assertEquals(MapConfigMerge.ALERT_M, assertThrows(MapConfigMerge.Conflict::class.java) { MapConfigMerge.merge(base.copy(alertM = 1000), base.copy(alertM = 200), base, MapConfigMerge.ALERT_M) }.field)
    }
}

