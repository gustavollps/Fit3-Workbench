package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class TilesAndGpsTest {
    @Test fun gpsOnIsExact() {
        assertTrue(Notifications.isGpsOn("GPS ON"))
        assertFalse(Notifications.isGpsOn("gps on")); assertFalse(Notifications.isGpsOn("GPS ON ")); assertFalse(Notifications.isGpsOn("GPS OFF"))
        assertFalse(Notifications.isGpsOn("")); assertFalse(Notifications.isGpsOn(null)); assertFalse(Notifications.isGpsOn("KITCHEN"))
        assertNull(Notifications.parse("GPS ON", 1))   // not a home label
    }

    @Test fun gpsNoticeContract() {
        // The face-pin patch matches the title even with no message body.
        assertTrue(GpsNotice.matches(GpsNotice.TITLE, GpsNotice.TEXT))
        assertEquals("", GpsNotice.TEXT)
        assertEquals("", Notifications.TEXT)
        assertEquals("Fit 3 Link", Notifications.TITLE)
        assertFalse(GpsNotice.matches(Notifications.TITLE, Notifications.TEXT))
        assertTrue(GpsNotice.ID != 1 && GpsNotice.ID != 8 && GpsNotice.ID != 21 && GpsNotice.CHANNEL != Notifications.CHANNEL)
        assertTrue(GpsServiceNotice.ID != GpsNotice.ID && GpsServiceNotice.ID != 1)
        assertTrue(GpsServiceNotice.CHANNEL != GpsNotice.CHANNEL && GpsServiceNotice.CHANNEL != Notifications.CHANNEL)
        assertFalse(GpsNotice.matches(GpsServiceNotice.TITLE, ""))
    }

    @Test fun gpsDecision() {
        assertEquals(GpsRequest.Action.IGNORE, GpsRequest.decide(true, true, true))
        assertEquals(GpsRequest.Action.IGNORE, GpsRequest.decide(true, false, false))
        assertEquals(GpsRequest.Action.NEED_ROUTE, GpsRequest.decide(false, false, true))
        assertEquals(GpsRequest.Action.NEED_LOCATION, GpsRequest.decide(false, true, false))
        assertEquals(GpsRequest.Action.START, GpsRequest.decide(false, true, true))
        assertEquals(GpsRequest.Action.NEED_PERMISSIONS, GpsRequest.decide(false, true, true, false))
        assertEquals(GpsRequest.Action.NEED_LOCATION, GpsRequest.decide(false, true, false, false))   // location is asked first
        assertEquals(GpsRequest.Action.IGNORE, GpsRequest.decide(true, true, true, false))
    }

    @Test fun encodeMatchesToolkitFormat() {
        // python3 watch/tiles_cfg.py (defaults 0,6,none,none,none): "TIL1" 00 06 ff ff ff + zlib.crc32 LE
        val cfg = BandInstall.encodeTilesCfg(BandInstall.TILE_DEFAULTS)
        assertEquals(13, cfg.size)
        assertArrayEquals(tilesCfgFile(0, 6, 255, 255, 255), cfg)
        assertEquals(BandInstall.TILE_DEFAULTS, BandInstall.decodeTilesCfg(cfg))
    }

    @Test fun roundTripAllSlots() {
        val sel = listOf(15, 0, 7, 255, 3)
        assertEquals(sel, BandInstall.decodeTilesCfg(BandInstall.encodeTilesCfg(sel)))
    }

    @Test fun encodeRejectsInvalid() {
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.encodeTilesCfg(listOf(16, 0, 0, 0, 0)) }
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.encodeTilesCfg(listOf(-1, 0, 0, 0, 0)) }
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.encodeTilesCfg(listOf(0, 0, 0, 0)) }
    }

    @Test fun crcIsChecked() {
        val cfg = BandInstall.encodeTilesCfg(listOf(1, 2, 3, 4, 5)); cfg[5] = 9
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.decodeTilesCfg(cfg) }
    }

    @Test fun duplicatesIgnoreNone() {
        assertEquals(emptySet<Int>(), TilesModel.duplicates(listOf(255, 255, 255, 0, 6)))
        assertEquals(setOf(6), TilesModel.duplicates(listOf(6, 0, 6, 255, 255)))
    }

    @Test fun optionsListNoneAndInstalledApps() {
        val names = List<String?>(16) { null }.toMutableList().also { it[0] = "Home"; it[6] = "To-do" }
        assertEquals(listOf(255, 0, 6), TilesModel.options(names))
        assertEquals(listOf(255, 0, 3, 6), TilesModel.optionsFor(names, 3))
        assertEquals(listOf(255, 0, 6), TilesModel.optionsFor(names, 6))
    }

    @Test fun installedShortcutsImmediatelyBecomesATileChoice() {
        val previous = BandUiJobs.appTable
        try {
            val cached = List<String?>(BandInstall.SLOTS) { if (it == 0) "Home Controls" else null }
            BandUiJobs.appTable = null
            assertEquals(cached, BandUiJobs.installedNames(cached))
            BandUiJobs.appTable = List(BandInstall.SLOTS) { slot ->
                when (slot) {
                    0 -> BandInstall.Slot("Home Controls", 100)
                    9 -> BandInstall.Slot("Shortcuts", 100)
                    else -> null
                }
            }
            val names = BandUiJobs.installedNames(cached)
            assertEquals("Shortcuts", names[9])
            assertEquals(listOf(BandInstall.TILE_NONE, 0, 9), TilesModel.options(names))
            // Removal also supersedes the persisted names, while preserving an assigned missing slot.
            BandUiJobs.appTable = List(BandInstall.SLOTS) { null }
            val removed = BandUiJobs.installedNames(names)
            assertEquals(listOf(BandInstall.TILE_NONE), TilesModel.options(removed))
            assertEquals(listOf(BandInstall.TILE_NONE, 9), TilesModel.optionsFor(removed, 9))
        } finally { BandUiJobs.appTable = previous }
    }

    @Test fun onlyMissingFileMeansDefaults() {
        assertEquals(BandInstall.TILE_DEFAULTS to true, TilesModel.fromBand(null))
        assertThrows(BandInstall.InstallException::class.java) { TilesModel.fromBand(ByteArray(13)) }
        assertEquals(listOf(1, 2, 3, 4, 5) to false, TilesModel.fromBand(tilesCfgFile(1, 2, 3, 4, 5)))
    }

    @Test fun readOrInitializeWritesCompanionSelectionWhenMissing() {
        val companion = listOf(0, 6, 3, 255, 255)
        val absent = MockBand()
        assertEquals(companion to true, TilesModel.readOrInitialize(BandFiles(absent.input, absent.output) { }, companion))
        assertArrayEquals(BandInstall.encodeTilesCfg(companion), absent.files[BandInstall.TILES_CFG])

        val existing = listOf(1, 2, 3, 4, 5)
        val present = MockBand(mutableMapOf(BandInstall.TILES_CFG to tilesCfgFile(1, 2, 3, 4, 5)))
        assertEquals(existing to false, TilesModel.readOrInitialize(BandFiles(present.input, present.output) { }, companion))
        assertArrayEquals(tilesCfgFile(1, 2, 3, 4, 5), present.files[BandInstall.TILES_CFG])
        assertTrue(present.log.none { it == "300" })

        val corrupt = MockBand(mutableMapOf(BandInstall.TILES_CFG to ByteArray(13)))
        assertThrows(DamagedBandFile::class.java) {
            TilesModel.readOrInitialize(BandFiles(corrupt.input, corrupt.output) { }, companion)
        }
        assertArrayEquals(ByteArray(13), corrupt.files[BandInstall.TILES_CFG])
        assertTrue(corrupt.log.none { it == "300" })
    }

    @Test fun originalChoicesAreDistinctAndOnlySupportedForFourPositions() {
        val choices = listOf(0, 254, 254, 254, 254)
        val encoded = BandInstall.encodeTilesCfg(choices)
        assertArrayEquals(tilesCfgFile(0, 254, 254, 254, 254), encoded)
        assertEquals(choices, BandInstall.decodeTilesCfg(encoded))
        assertEquals(choices, TilesModel.decodeSaved(TilesModel.encodeSaved(choices)))
        assertEquals(emptySet<Int>(), TilesModel.duplicates(choices))
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.encodeTilesCfg(listOf(254, 0, 0, 0, 0)) }
        assertThrows(BandInstall.InstallException::class.java) { BandInstall.decodeTilesCfg(tilesCfgFile(254, 0, 0, 0, 0)) }
        assertNull(TilesModel.decodeSaved("254,0,0,0,0"))
        val names = List<String?>(16) { if (it == 3) "App" else null }
        assertEquals(listOf(255, 3), TilesModel.optionsFor(names, 3, 0))
        assertEquals(listOf(255, 254, 3), TilesModel.optionsFor(names, 254, 1))
    }

    @Test fun savedSelection() {
        assertEquals(listOf(0, 255, 3, 255, 15), TilesModel.decodeSaved(TilesModel.encodeSaved(listOf(0, 255, 3, 255, 15))))
        assertNull(TilesModel.decodeSaved(null)); assertNull(TilesModel.decodeSaved("1,2")); assertNull(TilesModel.decodeSaved("1,2,3,4,99")); assertNull(TilesModel.decodeSaved("a,b,c,d,e"))
    }
}
