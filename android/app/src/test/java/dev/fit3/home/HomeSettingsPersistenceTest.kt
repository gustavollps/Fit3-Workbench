package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class HomeSettingsPersistenceTest {
    private class Store(var value: CloudConfig? = null) : CloudStore {
        var writes = 0
        override fun loadCloud() = value
        override fun saveCloud(cloud: CloudConfig) { cloud.validate(); value = cloud; writes++ }
    }
    private fun cloud(scenes: Map<String, CloudScene> = emptyMap()) = CloudConfig("us", "access123", "secret123", scenes)

    @Test fun confirmedSceneIsSavedAndUnchangedDraftDoesNotCancelWorkAgain() {
        val initial = cloud()
        val store = Store(initial)
        var home = ""
        val persistence = HomeSettingsPersistence(store, initial, "", initial, { home = it })
        assertTrue(persistence.save(initial, "home1"))
        assertEquals("home1", home)
        assertEquals(0, store.writes)
        val scene = CloudScene("home1", "scene1", "a".repeat(64), "All off")
        val changed = cloud(mapOf("ALL_OFF" to scene))
        assertTrue(persistence.save(changed, "home1"))
        assertEquals(scene, store.value!!.scenes["ALL_OFF"])
        assertTrue(persistence.save(changed, "home1"))
        assertEquals(1, store.writes)
    }

    @Test fun exitSavesBeforeClosingAndRejectsInvalidDraft() {
        val initial = cloud()
        val store = Store(initial)
        val persistence = HomeSettingsPersistence(store, initial, "home1", initial, {})
        var closed = false
        val invalid = CloudConfig("us", "bad", "secret123", emptyMap())
        assertFalse(leaveHomeSettings({ persistence.save(invalid, "home1") }, { closed = true }))
        assertFalse(closed)
        val changed = cloud(mapOf("ALL_OFF" to CloudScene("home1", "scene1", "a".repeat(64), "All off")))
        assertTrue(leaveHomeSettings({ persistence.save(changed, "home1") }, {
            assertEquals(changed, store.value)
            closed = true
        }))
        assertTrue(closed)
    }

    @Test fun untouchedEmptyFormCanBeClosed() {
        val store = Store()
        val empty = CloudConfig("us", "", "", emptyMap())
        val persistence = HomeSettingsPersistence(store, null, "", empty, {})
        assertTrue(persistence.save(empty, ""))
        assertEquals(0, store.writes)
    }

    @Test fun invalidDraftDoesNotReplaceSavedCredentialsOrHome() {
        val initial = cloud()
        val store = Store(initial)
        var home = "home1"
        val persistence = HomeSettingsPersistence(store, initial, home, initial, { home = it })
        assertFalse(persistence.save(CloudConfig("us", "bad", "secret123", emptyMap()), "home2"))
        assertFalse(persistence.save(cloud(mapOf("ALL_OFF" to CloudScene("home1", "scene1", "a".repeat(64), "x"))), "bad home"))
        assertEquals(initial, store.value)
        assertEquals("home1", home)
        assertEquals(0, store.writes)
    }
}
