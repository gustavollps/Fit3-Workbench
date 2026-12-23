package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test
import org.json.JSONObject

class BandAppsCacheTest {
    @Test fun roundTripPreservesMissingTombstoneAndInstalledSlots() {
        val slots = MutableList<BandInstall.Slot?>(BandInstall.SLOTS) { null }
        slots[3] = BandInstall.Slot(null, 8, "a".repeat(64))
        slots[8] = BandInstall.Slot("Map", 27732, "b".repeat(64))
        slots[9] = BandInstall.Slot("Dice", 4000, "c".repeat(64), "1.5")
        val snapshot = BandAppsCache.Snapshot(slots, 1_800_000_000_000L)
        assertEquals(snapshot, BandAppsCache.decode(BandAppsCache.encode(snapshot)))
        assertNull(BandAppsCache.decode(null))
    }

    @Test fun malformedOrIncompleteCacheIsUnknownNotAnEmptyBand() {
        val empty = BandAppsCache.encode(BandAppsCache.Snapshot(List(BandInstall.SLOTS) { null }, 1234L))
        assertNotNull(BandAppsCache.decode(empty))
        assertNull(BandAppsCache.decode("garbage"))
        assertNull(BandAppsCache.decode(JSONObject(empty).put("slots", org.json.JSONArray()).toString()))
        assertNull(BandAppsCache.decode(JSONObject(empty).put("at", 0).toString()))
        val badSlot = JSONObject(empty)
        badSlot.getJSONArray("slots").put(1, JSONObject().put("name", "Map").put("size", -1))
        assertNull(BandAppsCache.decode(badSlot.toString()))
        badSlot.getJSONArray("slots").put(1, JSONObject().put("name", "Map").put("size", 50).put("sha256", "bad"))
        assertNull(BandAppsCache.decode(badSlot.toString()))
    }

    @Test fun aLargeAppSlotUpToTheReadLimitRoundTripsAndOneMoreByteIsRejected() {
        for (size in listOf(141_440, 65_537, BandInstall.READ_LIMIT)) {      // 141,440 bytes is a real app; 65,537 was refused before the limit was raised
            val slots = MutableList<BandInstall.Slot?>(BandInstall.SLOTS) { null }
            slots[2] = BandInstall.Slot("Big", size, "c".repeat(64))
            val snapshot = BandAppsCache.Snapshot(slots, 1_800_000_000_000L)
            assertEquals(snapshot, BandAppsCache.decode(BandAppsCache.encode(snapshot)))
        }
        val over = MutableList<BandInstall.Slot?>(BandInstall.SLOTS) { null }
        over[0] = BandInstall.Slot("Huge", BandInstall.READ_LIMIT + 1, "d".repeat(64))
        assertThrows(IllegalArgumentException::class.java) { BandAppsCache.encode(BandAppsCache.Snapshot(over, 5L)) }
        // a stored text that is over the limit decodes as unknown, not as an empty band
        val empty = BandAppsCache.encode(BandAppsCache.Snapshot(List(BandInstall.SLOTS) { null }, 1234L))
        val bad = JSONObject(empty)
        bad.getJSONArray("slots").put(0, JSONObject().put("name", "Huge").put("size", BandInstall.READ_LIMIT + 1))
        assertNull(BandAppsCache.decode(bad.toString()))
    }
}
