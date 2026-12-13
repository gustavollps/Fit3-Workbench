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

    @Test fun legacySelectorHelpersStillMigrate() {
        val old = List(5) { "CUSTOM_${it+1}" }
        assertEquals(old + listOf("BEDROOM_LIGHTS", "OFFICE_LIGHTS"), Settings.migrateSelectors(old))
        val legacy = listOf("KITCHEN_LIGHTS", "LIVING_ROOM_LIGHTS", "POOL_LIGHTS", "PORCH_LIGHTS", "BUG_TRAP", "BEDROOM_LIGHTS", "OFFICE_LIGHTS")
        assertEquals(Settings.defaultSelectors, Settings.fromLegacyOrder(legacy))
        assertEquals(Settings.defaultSelectors, Settings.fromLegacyOrder(legacy.take(5)))
        listOf(Settings.defaultLabels.take(7), Settings.defaultLabels.take(7) + "A  B", Settings.defaultLabels.take(7) + "TOO LONG LABEL", Settings.defaultLabels.take(7) + "BED", Settings.defaultLabels.dropLast(1) + "kitchen", Settings.defaultLabels.dropLast(1) + "KITCHEN").forEach {
            assertThrows(IllegalArgumentException::class.java) { settings.copy(labels = it).validate() }
        }
    }

    @Test fun slotMappingIsFixed() {
        assertEquals(listOf("KITCHEN_LIGHTS", "LIVING_ROOM_LIGHTS", "BUG_TRAP", "PORCH_LIGHTS", "POOL_LIGHTS", "OFFICE_LIGHTS", "BEDROOM_LIGHTS", "ALL_OFF"), (1..8).map { Settings.key(it) })
        assertThrows(IllegalArgumentException::class.java) { Protocol.validate(Command(Protocol.SET, 8, 1, 1)) }
        assertEquals(Settings.defaultLabels, Settings.withAllOff(Settings.defaultLabels.take(7)))
    }

    @Test fun gatewaySettingsMigrationKeepsLabels() {
        val keys = Settings.defaultSelectors.joinToString(",")
        assertEquals(listOf("A", "B", "C", "D", "E", "F", "G", "ALL OFF"), Settings.labelsFromGateway(keys, "A,B,C,D,E,F,G"))
        assertEquals(listOf("A", "B", "C", "D", "E", "F", "G", "OFF"), Settings.labelsFromGateway(keys, "A,B,C,D,E,F,G,OFF"))
        // Old settings with OFFICE/BED keys swapped: each name follows the light it used to control.
        val swapped = Settings.defaultSelectors.toMutableList().apply { this[5] = "BEDROOM_LIGHTS"; this[6] = "OFFICE_LIGHTS" }.joinToString(",")
        assertEquals(listOf("A", "B", "C", "D", "E", "G", "F", "H"), Settings.labelsFromGateway(swapped, "A,B,C,D,E,F,G,H"))
        // Before configurable names: defaults (old "N RUN" order maps onto the same fixed keys).
        assertEquals(Settings.defaultLabels, Settings.labelsFromGateway("KITCHEN_LIGHTS,LIVING_ROOM_LIGHTS,POOL_LIGHTS,PORCH_LIGHTS,BUG_TRAP", null))
        // Unknown custom keys cannot be mapped: names stay in slot order.
        assertEquals(listOf("A", "B", "C", "D", "E", "F", "G", "ALL OFF"), Settings.labelsFromGateway(List(7) { "CUSTOM_$it" }.joinToString(","), "A,B,C,D,E,F,G"))
        assertEquals(Settings.defaultLabels, Settings.labelsFromGateway(keys, "a,b"))
        assertEquals(Settings.defaultLabels, Settings.labelsFromGateway(null, null))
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

    @Test fun existingSevenSceneConfigSurvivesSettingsSave() {
        // This is the same JSON envelope encrypted by SettingsStore in previous releases.
        val original = CloudConfig(cloud.region, cloud.accessId, cloud.accessSecret, cloud.scenes - "ALL_OFF")
        val previouslyStored = original.toJson()
        val loaded = CloudConfig.fromJson(previouslyStored)
        val untouchedDraft = loaded.scenes.toMutableMap()
        val saved = CloudConfig(loaded.region, loaded.accessId, loaded.accessSecret, untouchedDraft.toMap())
        val reopened = CloudConfig.fromJson(saved.toJson())
        assertEquals(original, reopened)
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
        // A leftover "devices" field is ignored.
        assertEquals(cloud, CloudConfig.fromJson(cloud.toJson().dropLast(1) + ",\"devices\":{\"OFFICE_LIGHTS\":{\"device_id\":\"d\",\"code\":\"switch_1\"}}}"))
        // Invalid settings never reach the network.
        val fake = FakeTuya()
        val broken = Settings(CloudConfig(cloud.region, "x", cloud.accessSecret, cloud.scenes))
        assertEquals(3, Backend(broken) { fake.cloud() }.execute(Command(3, 1, 0, 1)).status)
        assertTrue(fake.calls.isEmpty())
    }
}
