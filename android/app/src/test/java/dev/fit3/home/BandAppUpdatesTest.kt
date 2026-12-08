package dev.fit3.home

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import java.nio.file.Files
import java.util.Base64
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference

class BandAppUpdatesTest {
    private fun entry(data: ByteArray) = BandApps.Entry("photo_app.f3x", "Photo", data.size, BandInstall.sha256(data), BandApps.Kind.APP, "1.0")
    private fun envelope(base: BandApps.Entry, bytes: ByteArray) = JSONObject().apply {
        put("base_sha256", base.sha256); put("file", base.file); put("name", base.name); put("kind", "app")
        put("size", bytes.size); put("sha256", BandInstall.sha256(bytes)); put("version", "1.1")
        put("data", Base64.getEncoder().encodeToString(bytes))
    }

    @Test fun validatesAndCapturesPrivateSnapshot() {
        val original = f3xFile("Photo", seed = 1); val replacement = f3xFile("Photo", seed = 2); val base = entry(original)
        val dir = Files.createTempDirectory("f3x-updates").toFile()
        try {
            val file = dir.resolve(base.file + ".json")
            file.writeText(envelope(base, replacement).toString())
            val snapshot = BandAppUpdates.snapshot(BandApps.Index(listOf(base)), dir)
            assertEquals(BandInstall.sha256(replacement), snapshot.index.entries.single().sha256)
            assertEquals("1.1", snapshot.index.versionOf("Photo", BandInstall.sha256(replacement)))
            file.writeText("corrupt")
            assertArrayEquals(replacement, snapshot.privateBytes(base.file, BandInstall.sha256(replacement)))
            assertThrows(BandInstall.InstallException::class.java) { snapshot.privateBytes(base.file, base.sha256) }
            val invalid = BandAppUpdates.snapshot(BandApps.Index(listOf(base)), dir)
            assertThrows(BandInstall.InstallException::class.java) { invalid.privateBytes(base.file, base.sha256) }
        } finally { dir.deleteRecursively() }
    }

    @Test fun unbundledEntryHasNoBytesUntilAPrivateUpdateSuppliesThem() {
        val original = f3xFile("Probe", seed = 1); val replacement = f3xFile("Probe", seed = 2)
        val base = entry(original).copy(file = "probe.f3x", name = "Probe", kind = BandApps.Kind.TEST, bundled = false)
        val noAssets = { path: String -> throw java.io.FileNotFoundException(path) }
        val dir = Files.createTempDirectory("f3x-unbundled").toFile()
        try {
            val none = BandAppUpdates.snapshot(BandApps.Index(listOf(base)), dir)
            assertFalse(none.hasBytes(base))
            val e = assertThrows(BandInstall.InstallException::class.java) { none.bytes(base, noAssets) }
            assertTrue(e.message!!.contains("not bundled") && e.message!!.contains("install-private"))
            dir.resolve(base.file + ".json").writeText(envelope(base, replacement).toString().replace("\"photo_app.f3x\"", "\"probe.f3x\"").replace("\"Photo\"", "\"Probe\"").replace("\"app\"", "\"test\""))
            val updated = BandAppUpdates.snapshot(BandApps.Index(listOf(base)), dir)
            val shown = updated.index.entries.single()
            assertFalse(shown.bundled)                                // the flag round-trips through decode
            assertTrue(updated.hasBytes(shown))
            assertArrayEquals(replacement, updated.bytes(shown, noAssets))
        } finally { dir.deleteRecursively() }
    }

    @Test fun privateRequestRequiresCatalogFileAndDigest() {
        val hash = "a".repeat(64)
        val request = BandRequest.of("task", "INSTALL_PRIVATE", null, hash, null, false, "photo_app.f3x")
        assertEquals(hash, request.expectedHash)
        assertEquals(hash, BandRequest.of("task", "PUBLISH_PRIVATE", null, hash, null, false, "photo_app.f3x").expectedHash)
        assertEquals("photo_app.f3x", request.path)
        assertThrows(IllegalArgumentException::class.java) { BandRequest.of("task", "INSTALL_PRIVATE", null, hash, null, false, "../photo_app.f3x") }
        assertThrows(IllegalArgumentException::class.java) { BandRequest.of("task", "INSTALL_PRIVATE", null, "bad", null, false, "photo_app.f3x") }
        assertThrows(IllegalArgumentException::class.java) { BandRequest.of("task", "INSTALL_PRIVATE", byteArrayOf(1), hash, null, false, "photo_app.f3x") }
    }

    @Test fun genericInstallCannotReplaceActiveCatalogWithOlderBytes() {
        val original = f3xFile("Photo", seed = 1); val replacement = f3xFile("Photo", seed = 2); val base = entry(original)
        val dir = Files.createTempDirectory("f3x-generic-install").toFile()
        try {
            val file = dir.resolve(base.file + ".json")
            file.writeText(envelope(base, replacement).toString())
            val active = BandAppUpdates.snapshot(BandApps.Index(listOf(base)), dir)
            active.checkGenericInstall(replacement)
            active.checkGenericInstall(f3xFile("Other", seed = 3))
            assertThrows(BandInstall.InstallException::class.java) { active.checkGenericInstall(original) }
            file.writeText("corrupt")
            val invalid = BandAppUpdates.snapshot(BandApps.Index(listOf(base)), dir)
            assertThrows(BandInstall.InstallException::class.java) { invalid.checkGenericInstall(original) }
        } finally { dir.deleteRecursively() }
    }

    @Test fun publicationValidatesAndSerializesWithInstall() {
        val base = entry(f3xFile("Photo", seed = 1)); val replacement = f3xFile("Photo", seed = 2)
        val hash = BandInstall.sha256(replacement); val index = BandApps.Index(listOf(base))
        val dir = Files.createTempDirectory("f3x-publication").toFile()
        val entered = CountDownLatch(1); val release = CountDownLatch(1); val completed = CountDownLatch(1)
        val failure = AtomicReference<Throwable>()
        try {
            val text = envelope(base, replacement).toString()
            dir.resolve(".pending-$hash.json").writeText(text)
            val install = Thread { BandAppUpdates.serialized { entered.countDown(); release.await(5, TimeUnit.SECONDS) } }
            install.start(); assertTrue(entered.await(5, TimeUnit.SECONDS))
            val publish = Thread {
                try { BandAppUpdates.publish(index, dir, base.file, hash) }
                catch (e: Throwable) { failure.set(e) }
                finally { completed.countDown() }
            }
            publish.start()
            assertFalse(completed.await(150, TimeUnit.MILLISECONDS))
            release.countDown(); assertTrue(completed.await(5, TimeUnit.SECONDS))
            install.join(5000); publish.join(5000)
            assertNull(failure.get())
            val published = dir.resolve(base.file + ".json")
            assertEquals(text, published.readText())
            dir.resolve(".pending-$hash.json").writeText("invalid")
            assertThrows(BandInstall.InstallException::class.java) { BandAppUpdates.publish(index, dir, base.file, hash) }
            assertEquals(text, published.readText())
            assertThrows(BandInstall.InstallException::class.java) { BandAppUpdates.publish(index, dir, "other.f3x", hash) }
        } finally { release.countDown(); dir.deleteRecursively() }
    }

    @Test fun rejectsTamperedOrWrongIdentityAndIgnoresOldBase() {
        val original = f3xFile("Photo", seed = 1); val replacement = f3xFile("Photo", seed = 2); val base = entry(original)
        val dir = Files.createTempDirectory("f3x-updates").toFile()
        try {
            val file = dir.resolve(base.file + ".json")
            for (bad in listOf(envelope(base, replacement).put("name", "Other"),
                    envelope(base, replacement).put("data", Base64.getEncoder().encodeToString(original)),
                    envelope(base, replacement).put("file", "../other.f3x"))) {
                file.writeText(bad.toString())
                val snap = BandAppUpdates.snapshot(BandApps.Index(listOf(base)), dir)
                assertThrows(BandInstall.InstallException::class.java) { snap.privateBytes(base.file, base.sha256) }
            }
            file.writeText(envelope(base, replacement).put("base_sha256", "0".repeat(64)).toString())
            val stale = BandAppUpdates.snapshot(BandApps.Index(listOf(base)), dir)
            assertEquals(base, stale.index.entries.single())
            assertThrows(BandInstall.InstallException::class.java) { stale.privateBytes(base.file, BandInstall.sha256(replacement)) }
            file.writeText("x".repeat(BandAppUpdates.MAX_ENVELOPE + 1))
            val huge = BandAppUpdates.snapshot(BandApps.Index(listOf(base)), dir)
            assertThrows(BandInstall.InstallException::class.java) { huge.privateBytes(base.file, base.sha256) }
        } finally { dir.deleteRecursively() }
    }
}
