package dev.fit3.home

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import java.nio.file.Files

class MapLibraryDiskTest {
    @Test fun independentRecordsAndCapacity() {
        val dir = Files.createTempDirectory("maps-test").toFile()
        try {
            val disk = MapLibraryDisk(dir)
            val ids = (1..20).map { disk.create(JSONObject().put("name", "Map $it").put("map", "bytes-$it").put("route", "route-$it")) }
            assertEquals(20, disk.files().size)
            assertEquals(20, ids.toSet().size)
            val first = disk.read(disk.path(ids[0])); first.put("name", "Renamed"); disk.write(ids[0], first)
            assertEquals("Renamed", disk.read(disk.path(ids[0])).getString("name"))
            assertEquals("bytes-2", disk.read(disk.path(ids[1])).getString("map"))
            try { disk.create(JSONObject().put("name", "Overflow")); fail("accepted a 21st map") } catch (_: IllegalArgumentException) { }
            assertTrue(disk.path(ids[1]).delete())
            disk.create(JSONObject().put("name", "Replacement"))
            assertEquals(20, disk.files().size)
        } finally { dir.deleteRecursively() }
    }

    @Test fun rejectPathTraversalAndPreserveCorruptRecord() {
        val dir = Files.createTempDirectory("maps-test").toFile()
        try {
            val disk = MapLibraryDisk(dir)
            try { disk.path("../bad"); fail("accepted path traversal") } catch (_: IllegalArgumentException) { }
            val id = disk.create(JSONObject().put("name", "Original"))
            disk.path(id).writeText("broken")
            assertEquals(listOf(disk.path(id)), disk.files())
            try { disk.read(disk.path(id)); fail("accepted corrupted JSON") } catch (_: org.json.JSONException) { }
            assertTrue(disk.path(id).exists())
        } finally { dir.deleteRecursively() }
    }
}
