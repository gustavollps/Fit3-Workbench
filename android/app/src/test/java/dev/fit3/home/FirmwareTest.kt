package dev.fit3.home

import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.security.MessageDigest
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

private fun crc(b: ByteArray) = CRC32().apply { update(b) }.value
private fun le(v: Long) = ByteArray(4) { (v shr (8 * it)).toByte() }
private fun sha(b: ByteArray) = MessageDigest.getInstance("SHA-256").digest(b).joinToString("") { "%02x".format(it) }
private fun zip1(name: String, raw: ByteArray) = ByteArrayOutputStream().also { o -> ZipOutputStream(o).use { z -> z.putNextEntry(ZipEntry(name)); z.write(raw); z.closeEntry() } }.toByteArray()

/** A small FWD package built as validate_fwd.py expects it: one main image component, the "updater" being any bytes whose SHA-256 the test passes as the stock hash. */
class SyntheticFwd(val updater: ByteArray = ByteArray(64) { (it * 3).toByte() }) {
    private fun padVersion() = "R390XXU0AZA3".toByteArray().copyOf(64)
    fun mainImage(): ByteArray {
        val raw = ByteArray(0x1010 + 32) { (it % 251).toByte() }
        val len = raw.size
        raw.fill(0, 0x1000, 0x1010); le(0x11223344).copyInto(raw, 0x1000); le(0xdeaddeadL).copyInto(raw, 0x1004); le(len.toLong()).copyInto(raw, 0x100c)
        val nm = raw.copyOf(len); for (k in 0..3) nm[k] = 0xFF.toByte(); nm.fill(0, 0x1000, 0x1010)
        // the stored CRC covers the image with the header zeroed, then goes into the header (0x1000..0x100f is zeroed in nm, so set after hashing)
        val nm2 = nm.copyOf(); le(crc(nm2)).copyInto(raw, 0x1008)
        return raw
    }
    fun build(raw: ByteArray = mainImage(), tamper: (ByteArray) -> Unit = {}): ByteArray {
        val z = zip1("main.bin", raw)
        val path = "/user/ota/app/best1502x_b319_user.bin".toByteArray().copyOf(116)
        val entry = ByteArray(128); entry[0] = 1; entry[2] = 0x74
        val catalogueEnd = 80 + 128
        val start = catalogueEnd + 4
        le(start.toLong()).copyInto(entry, 4); le(z.size.toLong()).copyInto(entry, 8); path.copyInto(entry, 12)
        val head = ByteArray(80); le(0x7e5a5a5aL).copyInto(head, 0); padVersion().copyInto(head, 4); head[69] = 0x18; head[70] = 1
        le(raw.size.toLong()).copyInto(head, 72); le(0).copyInto(head, 76)
        val cat = head + entry
        val packet = cat + le(crc(cat)) + z + le(crc(raw))
        val hdr = ByteArray(92); le(0x7e5a5a60L).copyInto(hdr, 0); padVersion().copyInto(hdr, 4); le(2).copyInto(hdr, 72)
        le(92).copyInto(hdr, 76); le(updater.size.toLong()).copyInto(hdr, 80); le(92L + updater.size + 4).copyInto(hdr, 84); le(packet.size.toLong()).copyInto(hdr, 88)
        val all = hdr + updater + le(crc(updater)) + packet + le(crc(packet))
        tamper(all); return all
    }
}

class FirmwarePackageTest {
    private val fwd = SyntheticFwd()
    private fun validate(b: ByteArray) = FirmwarePackage.validate(b, sha(fwd.updater), sizeLimits = false)

    @Test fun acceptsAWellFormedPackage() {
        val b = fwd.build(); val i = validate(b)
        assertEquals(1, i.components); assertEquals(sha(b), i.sha256); assertNull(i.known)
    }

    @Test fun sizeLimitsApplyByDefault() {
        assertThrows(FirmwarePackage.FirmwareException::class.java) { FirmwarePackage.validate(fwd.build(), sha(fwd.updater)) }
    }

    @Test fun everyRegionIsProtected() {
        val good = fwd.build()
        // header magic, version, updater, packet header, catalogue, component bytes, main image body, trailing CRC, truncation, trailing junk
        listOf(0, 10, 92 + 5, 92 + 64 + 4 + 2, 92 + 64 + 4 + 75, 92 + 64 + 4 + 80 + 128 + 4 + 40, good.size - 3).forEach { at ->
            val bad = good.clone().also { it[at] = (it[at] + 1).toByte() }
            assertThrows("byte $at", FirmwarePackage.FirmwareException::class.java) { validate(bad) }
        }
        assertThrows(FirmwarePackage.FirmwareException::class.java) { validate(good.copyOf(good.size - 1)) }
        assertThrows(FirmwarePackage.FirmwareException::class.java) { validate(good + byteArrayOf(0)) }
        assertThrows(FirmwarePackage.FirmwareException::class.java) { validate(ByteArray(10)) }
    }

    @Test fun refusesAnotherUpdater() {
        val other = SyntheticFwd(ByteArray(64) { 9 }).build()
        assertThrows(FirmwarePackage.FirmwareException::class.java) { validate(other) }      // its updater does not hash to the stock one
    }

    @Test fun refusesADamagedMainImageHeader() {
        val raw = fwd.mainImage().also { it[0x1008] = (it[0x1008] + 1).toByte() }
        assertThrows(FirmwarePackage.FirmwareException::class.java) { validate(fwd.build(raw)) }
    }

    /** The real stock package (git-ignored research file) must pass: the Kotlin port agrees with validate_fwd.py. */
    @Test fun acceptsTheRealStockPackage() {
        val f = java.io.File("../../.research/fit3-flasher/firmware/stock-aza3.bin")
        assumeTrue("no stock package", f.isFile)
        val i = FirmwarePackage.validate(f.readBytes())
        assertEquals(73, i.components); assertEquals("stock-aza3.bin", i.known?.file)
        assertFalse(i.known!!.patched)
    }

    @Test fun builtPackagesPass() {
        val dir = java.io.File("../../build/flash")
        val pkgs = dir.listFiles { x -> x.name.endsWith(".bin") }.orEmpty()
        assumeTrue("no build/flash/*.bin", pkgs.isNotEmpty())
        pkgs.forEach { assertTrue(it.name, FirmwarePackage.validate(it.readBytes()).components > 0) }
    }


}

class FirmwareFlashTest {
    private val data = ByteArray(100_000) { (it * 31 + 7).toByte() }      // three blocks of 39,600 bytes
    private class Mock(val band: MockBand, val before: (String) -> Unit = {}) : FirmwareFlash.Sessions {
        val sessions = ArrayList<String>()
        override fun <T> run(who: String, timeoutMs: Long, idleMs: Long, work: (BandFiles) -> T): T {
            sessions += who; before(who)
            return work(BandFiles(band.input, band.output) { })
        }
    }
    private val noPause: (Long) -> Unit = { }

    @Test fun fullFlashFollowsThePcOrderAndSendsTheCommandLast() {
        val b = MockBand(); val m = Mock(b); val stages = ArrayList<FirmwareFlash.Stage>()
        val r = FirmwareFlash.run(data, true, m, noPause, stage = { s, _, _ -> if (stages.lastOrNull() != s) stages += s })
        assertTrue(r is FirmwareFlash.Result.UpdateStarted); assertNull((r as FirmwareFlash.Result.UpdateStarted).reply)
        assertEquals(listOf("Firmware upload", "Firmware check", "Firmware update start"), m.sessions)
        assertEquals(listOf(FirmwareFlash.Stage.UPLOADING, FirmwareFlash.Stage.VERIFYING, FirmwareFlash.Stage.STARTING, FirmwareFlash.Stage.SENT), stages)
        assertArrayEquals(data, b.files[BandFiles.OTA_PATH])
        assertEquals("00AT^OTA_UPDATE", b.log.last()); assertEquals(1, b.log.count { it == "00AT^OTA_UPDATE" })
        assertTrue(b.log.indexOf("34") < b.log.indexOfFirst { it.startsWith("061") })       // written, then read back, then the command
    }

    @Test fun theSecondStepSendsOnlyTheCommand() {
        val b = MockBand(); val m = Mock(b); val stages = ArrayList<FirmwareFlash.Stage>()
        val r = FirmwareFlash.sendUpdate(m, stage = { s, _, _ -> stages += s })
        assertNull(r.reply)
        assertEquals(listOf("Firmware update start"), m.sessions)
        assertEquals(listOf(FirmwareFlash.Stage.STARTING, FirmwareFlash.Stage.SENT), stages)
        assertEquals(listOf("00AT^OTA_UPDATE"), b.log.filter { it.startsWith("00AT") }); assertFalse(b.log.contains("300"))      // nothing is written or read
    }

    @Test fun theSecondStepHonoursAStopAndALostCommitRace() {
        val b = MockBand()
        assertThrows(FirmwareFlash.Cancelled::class.java) { FirmwareFlash.sendUpdate(Mock(b), cancelled = { true }) }
        assertThrows(FirmwareFlash.Cancelled::class.java) { FirmwareFlash.sendUpdate(Mock(b), commit = { false }) }
        assertFalse(b.log.contains("00AT^OTA_UPDATE"))
    }

    @Test fun withoutStartUpdateNothingIsInstalled() {
        val b = MockBand(); val r = FirmwareFlash.run(data, false, Mock(b), noPause)
        assertTrue(r is FirmwareFlash.Result.Verified); assertFalse(b.log.contains("00AT^OTA_UPDATE"))
    }

    @Test fun aDifferentFileOnTheBandStopsBeforeTheCommand() {
        val b = MockBand()
        val m = Mock(b) { who -> if (who == "Firmware check") b.files[BandFiles.OTA_PATH]!![60_000] = (b.files[BandFiles.OTA_PATH]!![60_000] + 1).toByte() }
        val e = assertThrows(BandFiles.BandException::class.java) { FirmwareFlash.run(data, true, m, noPause) }
        assertTrue(e.message!!, e.message!!.contains("NOT installing")); assertFalse(b.log.contains("00AT^OTA_UPDATE"))
        assertEquals(listOf("Firmware upload", "Firmware check"), m.sessions)
    }

    @Test fun aWrongSizeStopsBeforeTheCommand() {
        val b = MockBand()
        val m = Mock(b) { who -> if (who == "Firmware check") b.files[BandFiles.OTA_PATH] = b.files[BandFiles.OTA_PATH]!!.copyOf(99_000) }
        val e = assertThrows(BandFiles.BandException::class.java) { FirmwareFlash.run(data, true, m, noPause) }
        assertTrue(e.message!!.contains("NOT installing")); assertFalse(b.log.contains("00AT^OTA_UPDATE"))
    }

    @Test fun aBandThatRefusesTheWriteIsAnErrorAndSendsNoCommand() {
        val b = MockBand(refuseWrites = true)
        assertThrows(BandFiles.WriteNotStarted::class.java) { FirmwareFlash.run(data, true, Mock(b), noPause) }
        assertFalse(b.log.contains("00AT^OTA_UPDATE"))
    }

    @Test fun cancelDuringUploadOrReadBackNeverSendsTheCommand() {
        listOf(FirmwareFlash.Stage.UPLOADING, FirmwareFlash.Stage.VERIFYING).forEach { at ->
            val b = MockBand(); var current: FirmwareFlash.Stage? = null; var stop = false
            assertThrows(FirmwareFlash.Cancelled::class.java) {
                FirmwareFlash.run(data, true, Mock(b), noPause, cancelled = { stop }, stage = { s, done, total -> current = s; if (s == at && done > 0 && done < total) stop = true })
            }
            assertFalse(at.name, b.log.contains("00AT^OTA_UPDATE"))
        }
    }

    @Test fun aStopDuringTheGapBeforeTheCommandWins() {
        val b = MockBand(); var stop = false
        assertThrows(FirmwareFlash.Cancelled::class.java) { FirmwareFlash.run(data, true, Mock(b), { stop = true }, cancelled = { stop }) }
        assertFalse(b.log.contains("00AT^OTA_UPDATE"))
    }

    @Test fun aLostCommitRaceSendsNothing() {
        val b = MockBand()
        assertThrows(FirmwareFlash.Cancelled::class.java) { FirmwareFlash.run(data, true, Mock(b), noPause, commit = { false }) }
        assertFalse(b.log.contains("00AT^OTA_UPDATE"))
    }

    @Test fun beforeCommandRunsOnlyWhenTheCommandSessionStarts() {
        val b = MockBand(); var n = 0
        FirmwareFlash.run(data, true, Mock(b), noPause, beforeCommand = { n++ }); assertEquals(1, n)
        var m = 0; FirmwareFlash.run(data, false, Mock(MockBand()), noPause, beforeCommand = { m++ }); assertEquals(0, m)
    }

    @Test fun otaCommandIsOnlyEverTheOneConstant() = assertEquals("00AT^OTA_UPDATE", BandFiles.OTA_COMMAND)

    @Test fun verifyRefusesAnyOtherPath() {
        val f = BandFiles(MockBand().input, MockBand().output) { }
        assertThrows(IllegalArgumentException::class.java) { f.verifyIdentical("/user/hub/a00.f3x", data) }
    }
}

class FirmwareVerifiedSelectionTest {
    private val custom = FirmwareCatalog.ENTRIES.indexOfFirst { it.file == "out-music-native-3.bin" }
    private val stock = FirmwareCatalog.ENTRIES.indexOfFirst { it.file == "stock-aza3.bin" }

    @Test fun switchingFromUploadedCustomToStockCannotInstallTheOldCustomPackage() {
        val uploaded = FirmwareCatalog.ENTRIES[custom].sha256
        assertTrue(FirmwareCatalog.verifiedSelectionMatches(custom, uploaded, checking = false))
        assertFalse(FirmwareCatalog.verifiedSelectionMatches(stock, uploaded, checking = false))
    }

    @Test fun aMatchingStockUploadCanProceedAfterCheckingCompletes() {
        val uploaded = FirmwareCatalog.ENTRIES[stock].sha256
        assertTrue(FirmwareCatalog.verifiedSelectionMatches(stock, uploaded, checking = false))
        assertFalse(FirmwareCatalog.verifiedSelectionMatches(custom, uploaded, checking = false))
    }

    @Test fun evenAMatchingUploadCannotInstallDuringValidation() {
        for (selected in listOf(custom, stock)) {
            assertFalse(FirmwareCatalog.verifiedSelectionMatches(selected, FirmwareCatalog.ENTRIES[selected].sha256, checking = true))
        }
    }

    @Test fun noVerifiedRecordOrNoValidSelectionCannotInstall() {
        assertFalse(FirmwareCatalog.verifiedSelectionMatches(custom, null, checking = false))
        assertFalse(FirmwareCatalog.verifiedSelectionMatches(stock, null, checking = false))
        assertFalse(FirmwareCatalog.verifiedSelectionMatches(-1, FirmwareCatalog.ENTRIES[custom].sha256, checking = false))
    }
}

class FirmwareRequirementsTest {
    private val ok = FirmwareRequirements.Inputs(true, true, true, true, true, 80, false, true, true, true, true, "FLASH")
    @Test fun readyWhenEverythingHolds() = assertTrue(FirmwareRequirements.missing(ok).isEmpty())
    @Test fun eachRequirementBlocks() {
        listOf(ok.copy(nearbyPermission = false), ok.copy(notificationPermission = false), ok.copy(batteryOptimizationRemoved = false), ok.copy(bandBonded = false),
            ok.copy(linkFree = false), ok.copy(phoneBatteryPercent = 10), ok.copy(packageValid = false), ok.copy(confirmedVersion = false),
            ok.copy(confirmedCharger = false), ok.copy(confirmedRisk = false), ok.copy(typedFlash = "flash"), ok.copy(typedFlash = "")).forEach {
            assertEquals(it.toString(), 1, FirmwareRequirements.missing(it).size)
        }
    }
    @Test fun lowBatteryIsFineOnAChargerAndTypedFlashIgnoresSpaces() {
        assertTrue(FirmwareRequirements.missing(ok.copy(phoneBatteryPercent = 5, phoneCharging = true, typedFlash = " FLASH ")).isEmpty())
    }
}

class FlashLogTest {
    private fun log(): FlashLog { var s: String? = null; return FlashLog({ s }, { s = it }) }
    private fun rec(task: String, outcome: FlashOutcome, stage: String = "UPLOADING") = FlashRecord(task, "a".repeat(64), 1, "x", true, stage, outcome, "", 1)
    @Test fun keepsTheNewestFirstAndFive() {
        val l = log(); (1..7).forEach { l.put(rec("t$it", FlashOutcome.FAILED)) }
        assertEquals(listOf("t7", "t6", "t5", "t4", "t3"), l.all().map { it.task })
    }
    @Test fun aRunningRecordOfADeadProcessIsInterrupted() {
        val l = log(); l.put(rec("a", FlashOutcome.RUNNING))
        assertEquals(FlashOutcome.INTERRUPTED, l.latest(emptySet())!!.outcome); assertTrue(l.latest(emptySet())!!.detail.contains("Nothing was installed"))
        assertEquals(FlashOutcome.RUNNING, l.latest(setOf("a"))!!.outcome)
    }
    @Test fun interruptedWhileSendingTheCommandWarnsTheBandMayBeInstalling() {
        val l = log(); l.put(rec("a", FlashOutcome.RUNNING, FirmwareFlash.Stage.STARTING.name))
        assertTrue(l.latest(emptySet())!!.detail.contains("may be installing"))
    }
}
