package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class BackendTest {
    private val cloud = FakeTuya.config
    private val settings = Settings(cloud)
    private fun cloudJson(mutate: (MutableMap<String, Any?>) -> Unit = {}): String {
        @Suppress("UNCHECKED_CAST") val map = (PyJson.parse(cloud.toJson()) as Map<String, Any?>).toMutableMap()
        mutate(map)
        return PyJson.dumps(map)
    }

    @Test fun rejectsInvalidCommandLabels() {
        listOf(Settings.defaultLabels.take(7), Settings.defaultLabels.take(7) + "A  B", Settings.defaultLabels.take(7) + "TOO LONG LABEL", Settings.defaultLabels.take(7) + "BED", Settings.defaultLabels.dropLast(1) + "kitchen", Settings.defaultLabels.dropLast(1) + "KITCHEN").forEach {
            assertThrows(IllegalArgumentException::class.java) { settings.copy(labels = it).validate() }
        }
    }

    @Test fun slotMappingIsFixed() {
        assertEquals(listOf("KITCHEN_LIGHTS", "LIVING_ROOM_LIGHTS", "BUG_TRAP", "PORCH_LIGHTS", "POOL_LIGHTS", "OFFICE_LIGHTS", "BEDROOM_LIGHTS", "ALL_OFF"), (1..8).map { Settings.key(it) })
        assertThrows(IllegalArgumentException::class.java) { Protocol.validate(Command(Protocol.SET, 8, 1, 1)) }
    }

    private class MemoryStore(var cloud: CloudConfig? = null) : CloudStore {
        var saves = 0
        override fun loadCloud() = cloud
        override fun saveCloud(cloud: CloudConfig) { cloud.validate(); saves++; this.cloud = cloud }
    }

    @Test fun provisioningImportsOnceAndWorksWithoutAsset() {
        val empty = MemoryStore()
        assertTrue(Provisioning.importIfNeeded(empty) { cloudJson() })
        assertEquals(cloud, empty.cloud)
        // Existing valid config is preserved; the asset is not even read.
        val other = CloudConfig("eu", cloud.accessId, cloud.accessSecret, cloud.scenes)
        val kept = MemoryStore(other)
        assertFalse(Provisioning.importIfNeeded(kept) { fail("asset read"); null })
        assertEquals(other, kept.cloud); assertEquals(0, kept.saves)
        // Build without the secret asset: nothing imported, stored config keeps working.
        assertFalse(Provisioning.importIfNeeded(empty) { null })
        val none = MemoryStore()
        assertFalse(Provisioning.importIfNeeded(none) { null })
        assertNull(none.cloud)
        // Malformed asset fails loudly and stores nothing.
        listOf(cloudJson { it["region"] = "xx" }, cloudJson { it.remove("access_secret") }, "not json").forEach { bad ->
            val store = MemoryStore()
            assertThrows(IllegalArgumentException::class.java) { Provisioning.importIfNeeded(store) { bad } }
            assertNull(store.cloud)
        }
    }

    @Test fun sevenSceneConfigRoundTrips() {
        val stored = cloud.toJson()
        val loaded = CloudConfig.fromJson(stored)
        val untouchedDraft = loaded.scenes.toMutableMap()
        val saved = CloudConfig(loaded.region, loaded.accessId, loaded.accessSecret, untouchedDraft.toMap())
        val reopened = CloudConfig.fromJson(saved.toJson())
        assertEquals(cloud, reopened)
        assertEquals(7, reopened.scenes.size)
        assertEquals(cloud.accessId, reopened.accessId)
        assertEquals(cloud.accessSecret, reopened.accessSecret)
    }

    @Test fun cloudConfigValidationAndRedaction() {
        assertEquals(cloud, CloudConfig.fromJson(cloud.toJson()))
        assertFalse(cloud.toString().contains(cloud.accessSecret))
        assertFalse(settings.toString().contains(cloud.accessId))
        assertFalse(cloud.scenes.values.first().toString().contains("scene"))
        assertThrows(IllegalArgumentException::class.java) {
            CloudConfig(cloud.region, cloud.accessId, cloud.accessSecret, cloud.scenes.mapValues { (_, s) -> CloudScene(s.homeId, "../x", s.actionsSha256, s.name) }).validate()
        }
        assertThrows(IllegalArgumentException::class.java) {
            CloudConfig(cloud.region, cloud.accessId, cloud.accessSecret, cloud.scenes.mapValues { CloudScene("h", "s", "ABC", "n") }).validate()
        }
        // Partial setup can be saved; an unassigned button fails closed when used.
        val partial = CloudConfig(cloud.region, cloud.accessId, cloud.accessSecret, cloud.scenes.filterKeys { it != "OFFICE_LIGHTS" })
        partial.validate()
        assertThrows(IllegalArgumentException::class.java) {
            CloudConfig(cloud.region, cloud.accessId, cloud.accessSecret, cloud.scenes + ("UNKNOWN" to cloud.scenes.values.first())).validate()
        }
        // Invalid settings never reach the network.
        val fake = FakeTuya()
        val broken = Settings(CloudConfig(cloud.region, "x", cloud.accessSecret, cloud.scenes))
        assertEquals(3, Backend(broken) { fake.cloud() }.execute(Command(3, 1, 0, 1)).status)
        assertTrue(fake.calls.isEmpty())
    }
}
