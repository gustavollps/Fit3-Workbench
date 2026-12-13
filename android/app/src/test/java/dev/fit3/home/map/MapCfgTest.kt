package dev.fit3.home.map

import org.junit.Assert.*
import org.junit.Test

class MapCfgTest {
    @Test fun layoutIsExactlyTheWireFormat() {
        val b = MapCfg(0x0102).encode()
        assertEquals(22, b.size)
        assertEquals("MCF1", String(b, 0, 4, Charsets.ISO_8859_1))
        assertArrayEquals(byteArrayOf(2, 1, 45, 0, 0, 0, 75, 0, 1, 0, 25, 0, 3, 0, 3, 0, 0, 0), b.copyOfRange(4, 22))
    }
    @Test fun roundTripAndZeroMeansAlwaysOn() {
        for (s in MapCfg.CHOICES) assertEquals(MapCfg(s), MapCfg.decode(MapCfg(s).encode()))
        assertEquals(0, MapCfg.CHOICES.first())
    }
    @Test fun speedRoundTripAndLegacyDefault() {
        assertEquals(MapCfg(30, 83), MapCfg.decode(MapCfg(30, 83).encode()))
        val legacy = MapCfg(30).encode().also { it[6] = 0; it[7] = 0 }
        assertEquals(MapCfg(30, 45), MapCfg.decode(legacy))
        assertEquals(MapCfg(30, 1200), MapCfg.decode(MapCfg(30, 1200).encode()))
        assertNull(MapCfg.decode(legacy.also { it[6] = 0xb1.toByte(); it[7] = 4 })) // 1201
        assertThrows(IllegalArgumentException::class.java) { MapCfg(0, 0).encode() }
    }
    @Test fun stepModeAndLegacyRecords() {
        val steps = MapCfg(30, 45, MapCfg.MODE_STEPS, 80)
        assertEquals(steps, MapCfg.decode(steps.encode()))
        assertEquals(MapCfg(30), MapCfg.decode(steps.encode().copyOf(8)))
        assertNull(MapCfg.decode(steps.encode().copyOf(10)))
        assertNull(MapCfg.decode(steps.encode().also { it[8] = 2 }))
        assertNull(MapCfg.decode(steps.encode().also { it[10] = 0 }))
        assertThrows(IllegalArgumentException::class.java) { MapCfg(0, 45, 1, 201).encode() }
    }
    @Test fun musicRouteOnlyRoundTripsAndRejectsInvalidFlag() {
        for (enabled in listOf(false, true)) {
            val cfg = MapCfg(30, musicRouteOnly = enabled)
            assertEquals(cfg, MapCfg.decode(cfg.encode()))
        }
        assertEquals(MapCfg(30), MapCfg.decode(MapCfg(30).encode().copyOf(12)))
        assertNull(MapCfg.decode(MapCfg(30).encode().copyOf(13)))
        assertNull(MapCfg.decode(MapCfg(30).encode().also { it[12] = 2 }))
    }
    @Test fun paceMatchesEncodedSpeed() {
        assertEquals(30, MapCfg.paceSeconds(1200)) // 120 km/h = 0:30 min/km
        assertEquals(300, MapCfg.paceSeconds(120)) // 12 km/h = 5 min/km
        assertEquals(800, MapCfg.paceSeconds(45))  // 4.5 km/h = 13:20 min/km
        assertEquals(36000, MapCfg.paceSeconds(1)) // 0.1 km/h
        for (speed in 1..MapCfg.MAX_SPEED) {
            val pace = MapCfg.paceSeconds(speed)
            assertTrue(kotlin.math.abs(pace * speed - 36000) <= speed / 2)
        }
        assertThrows(IllegalArgumentException::class.java) { MapCfg.paceSeconds(0) }
    }
    @Test fun speedSliderAllocatesEightyPercentToTheFirstFortyKmh() {
        assertEquals(30, MapCfg.speedForProgress(0))
        assertEquals(1200, MapCfg.paceSeconds(MapCfg.speedForProgress(0))) // 20:00 min/km
        assertEquals(400, MapCfg.speedForProgress(800))
        assertEquals(1200, MapCfg.speedForProgress(1000))
        assertEquals(800, MapCfg.progressForSpeed(400))
        assertEquals(1000, MapCfg.progressForSpeed(1200))
        assertEquals(215, MapCfg.speedForProgress(400)) // midpoint of 3.0–40.0
        assertEquals(800, MapCfg.speedForProgress(900))
        for (speed in 30..400) assertEquals(speed, MapCfg.speedForProgress(MapCfg.progressForSpeed(speed)))
        for (speed in 401..1200) assertTrue(kotlin.math.abs(speed - MapCfg.speedForProgress(MapCfg.progressForSpeed(speed))) <= 2)
        for (p in 1..1000) assertTrue(MapCfg.speedForProgress(p) >= MapCfg.speedForProgress(p - 1))
        // Pace slider uses the same scale in reverse, so its selected rate stays identical.
        for (p in 0..1000) {
            val speed = MapCfg.speedForProgress(p)
            val paceProgress = MapCfg.SPEED_SLIDER_MAX - MapCfg.progressForSpeed(speed)
            assertEquals(speed, MapCfg.speedForProgress(MapCfg.SPEED_SLIDER_MAX - paceProgress))
        }
    }
    @Test fun legacySubMinimumSpeedRemainsDecodableAndMigratesForSelection() {
        assertEquals(MapCfg(0, 1), MapCfg.decode(MapCfg(0, 1).encode()))
        assertEquals(30, MapCfg.selectableSpeed(1))
        assertEquals(30, MapCfg.selectableSpeed(29))
        assertEquals(30, MapCfg.selectableSpeed(30))
        assertEquals(31, MapCfg.selectableSpeed(31))
        assertEquals(0, MapCfg.progressForSpeed(1))
    }
    @Test fun rejectsOutOfRangeShortAndForeign() {
        assertThrows(IllegalArgumentException::class.java) { MapCfg(3601).encode() }
        assertThrows(IllegalArgumentException::class.java) { MapCfg(-1).encode() }
        assertNull(MapCfg.decode(ByteArray(0)))
        assertNull(MapCfg.decode(MapCfg(5).encode().copyOf(7)))
        assertNull(MapCfg.decode(MapCfg(5).encode().also { it[0] = 'X'.code.toByte() }))
        assertNull(MapCfg.decode(MapCfg(5).encode().also { it[4] = 0x11; it[5] = 0x0E }))   // 3601
    }
    @Test fun alertFieldsRoundTripAndEncodeLittleEndian() {
        val cfg = MapCfg(30, alertPct = 50, alertS = 10, vibrate = false, repeatLaps = true)
        assertEquals(cfg, MapCfg.decode(cfg.encode()))
        assertArrayEquals(byteArrayOf(50, 0, 10, 0, 2, 0), cfg.encode().copyOfRange(14, 20))
        for (p in MapCfg.ALERT_CHOICES) for (v in listOf(false, true)) for (l in listOf(false, true)) {
            val c = MapCfg(0, alertPct = p, vibrate = v, repeatLaps = l)
            assertEquals(c, MapCfg.decode(c.encode()))
        }
        assertEquals(0, MapCfg.decode(MapCfg(0, alertPct = 0).encode())!!.alertPct)
    }
    @Test fun alertFieldsRejectOutOfRange() {
        assertThrows(IllegalArgumentException::class.java) { MapCfg(0, alertPct = 51).encode() }
        assertThrows(IllegalArgumentException::class.java) { MapCfg(0, alertPct = -1).encode() }
        assertThrows(IllegalArgumentException::class.java) { MapCfg(0, alertS = 0).encode() }
        assertThrows(IllegalArgumentException::class.java) { MapCfg(0, alertS = 11).encode() }
        assertNull(MapCfg.decode(MapCfg(0).encode().also { it[14] = 51 }))
        assertNull(MapCfg.decode(MapCfg(0).encode().also { it[16] = 0 }))
        assertNull(MapCfg.decode(MapCfg(0).encode().also { it[16] = 11 }))
        assertNull(MapCfg.decode(MapCfg(0).encode().also { it[18] = 8 }))
        assertNull(MapCfg.decode(MapCfg(0).encode().also { it[19] = 1 }))
        assertNull(MapCfg.decode(MapCfg(0).encode().copyOf(16)))
    }
    @Test fun shortRecordsGetAlertDefaults() {
        val cfg = MapCfg(30, 80, MapCfg.MODE_STEPS, 90, false, alertPct = 10, alertS = 7, vibrate = false, repeatLaps = false)
        val defaults = MapCfg(30, 80, MapCfg.MODE_STEPS, 90, false)
        assertEquals(25, defaults.alertPct); assertEquals(3, defaults.alertS); assertTrue(defaults.vibrate); assertTrue(defaults.repeatLaps)
        assertEquals(defaults, MapCfg.decode(cfg.encode().copyOf(14)))
        assertEquals(MapCfg(30, 80, MapCfg.MODE_STEPS, 90), MapCfg.decode(cfg.encode().copyOf(12)))
        assertEquals(MapCfg(30, 80), MapCfg.decode(cfg.encode().copyOf(8)))
    }
    @Test fun alertMetresRoundTripWithinBounds() {
        for (m in MapCfg.ALERT_M_CHOICES) {
            assertTrue(m in MapCfg.MIN_ALERT_M..MapCfg.MAX_ALERT_M)
            val c = MapCfg(0, alertM = m)
            assertEquals(c, MapCfg.decode(c.encode()))
        }
        assertArrayEquals(byteArrayOf(0x50, 0xc3.toByte()), MapCfg(0, alertM = 50000).encode().copyOfRange(20, 22))
        assertEquals(MapCfg(0, alertM = 50), MapCfg.decode(MapCfg(0, alertM = 50).encode()))
        assertThrows(IllegalArgumentException::class.java) { MapCfg(0, alertM = 49).encode() }
        assertThrows(IllegalArgumentException::class.java) { MapCfg(0, alertM = 50001).encode() }
        assertNull(MapCfg.decode(MapCfg(0).encode().also { it[20] = 49 }))
        assertNull(MapCfg.decode(MapCfg(0, alertM = 50000).encode().also { it[20] = 0x51 }))
        assertEquals(MapCfg(0, alertPct = 10), MapCfg.decode(MapCfg(0, alertPct = 10, alertM = 500).encode().copyOf(20)))   // a 20-byte record: percent alerts
        assertNull(MapCfg.decode(MapCfg(0).encode().copyOf(21)))
    }
    @Test fun paceViewIsFlagBitTwo() {
        val c = MapCfg(0, 100, paceView = true)
        assertEquals(c, MapCfg.decode(c.encode()))
        assertEquals((MapCfg.FLAG_VIBRATE or MapCfg.FLAG_LAPS or MapCfg.FLAG_PACE).toByte(), c.encode()[18])
        assertTrue(MapCfg.decode(MapCfg(0).encode().copyOf(20).also { it[18] = 7 })!!.paceView)
    }
}
