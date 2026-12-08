package dev.fit3.home

import dev.fit3.home.InstallProgress.Phase
import dev.fit3.home.InstallProgress.Step
import org.junit.Assert.*
import org.junit.Test

class InstallProgressTest {
    @Test fun startsAtZeroEndsAtOneHundredAndNeverGoesBack() {
        for (scanning in listOf(true, false)) {
            val steps = listOf(Phase.CHECK, Phase.WRITE, Phase.VERIFY, Phase.REREAD).flatMap { ph -> (0..8).map { Step(ph, it, 8) } }
            val p = steps.map { InstallProgress.percent(it, scanning) }
            assertEquals(0, p.first()); assertEquals(100, p.last())
            assertEquals(p, p.sorted())
        }
    }

    @Test fun anOutOfRangeStepIsClamped() {
        assertEquals(InstallProgress.percent(Step(Phase.WRITE, 8, 8), true), InstallProgress.percent(Step(Phase.WRITE, 99, 8), true))
        assertEquals(InstallProgress.percent(Step(Phase.WRITE, 0, 8), true), InstallProgress.percent(Step(Phase.WRITE, -3, 8), true))
        assertEquals(InstallProgress.percent(Step(Phase.WRITE, 0, 0), true), InstallProgress.percent(Step(Phase.WRITE, 0, 1), true))
    }

    @Test fun anInstallReportsAllFourPhasesInOrderThroughTheRealCode() {
        val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Other")))
        val seen = ArrayList<Step>()
        BandApps.installAndList(BandFiles(b.input, b.output) { }, f3xFile("Counter"), null, false, { }) { seen += it }
        assertEquals(listOf(Phase.CHECK, Phase.WRITE, Phase.VERIFY, Phase.REREAD), seen.map { it.phase }.distinct())
        assertEquals(seen.map { it.phase.ordinal }, seen.map { it.phase.ordinal }.sorted())
        val pct = seen.map { InstallProgress.percent(it, true) }
        assertEquals(pct, pct.sorted()); assertEquals(100, pct.last())
        val w = seen.filter { it.phase == Phase.WRITE }
        assertEquals(w.last().total, w.last().done)                       // the write ends complete
        assertEquals(0, w.first().done)                                    // reported before the first block goes out
    }

    @Test fun forcedSlotReadsOnlyThatSlotFirst() {
        val b = MockBand(mutableMapOf("/user/hub/a03.f3x" to f3xFile("Counter", seed = 2)))
        val seen = ArrayList<Step>()
        BandApps.installAndList(BandFiles(b.input, b.output) { }, f3xFile("Counter", seed = 4), 3, false, { }) { seen += it }
        assertEquals(listOf(Step(Phase.CHECK, 1, 1)), seen.filter { it.phase == Phase.CHECK })
    }

    @Test fun settingsFileProgressHasFixedPhaseSharesAndNeverGoesBack() {
        assertEquals(0, InstallProgress.cfgPercent(Step(Phase.CHECK, 0, 4)))
        assertEquals(20, InstallProgress.cfgPercent(Step(Phase.CHECK, 4, 4)))
        assertEquals(20, InstallProgress.cfgPercent(Step(Phase.WRITE, 0, 4)))
        assertEquals(60, InstallProgress.cfgPercent(Step(Phase.WRITE, 4, 4)))
        assertEquals(60, InstallProgress.cfgPercent(Step(Phase.VERIFY, 0, 4)))
        assertEquals(100, InstallProgress.cfgPercent(Step(Phase.VERIFY, 4, 4)))
        val steps = listOf(Phase.CHECK, Phase.WRITE, Phase.VERIFY).flatMap { ph -> (0..8).map { Step(ph, it, 8) } }
        val p = steps.map { InstallProgress.cfgPercent(it) }
        assertEquals(p, p.sorted()); assertTrue(p.all { it in 0..100 })
        assertEquals(InstallProgress.cfgPercent(Step(Phase.WRITE, 4, 4)), InstallProgress.cfgPercent(Step(Phase.WRITE, 9, 4)))      // clamped
        assertEquals(20, InstallProgress.cfgPercent(Step(Phase.WRITE, 0, 0)))                                                          // total 0 is safe
    }

    @Test fun withoutARereadTheThreeRemainingPhasesFillTheWholeRangeInOrder() {
        for (scanning in listOf(true, false)) {
            val steps = listOf(Phase.CHECK, Phase.WRITE, Phase.VERIFY).flatMap { ph -> (0..8).map { Step(ph, it, 8) } }
            val p = steps.map { InstallProgress.percent(it, scanning, rereads = false) }
            assertEquals(0, p.first()); assertEquals(100, p.last()); assertEquals(p, p.sorted())
            // the phase boundaries meet: the end of one phase is where the next starts (the shares add up to 100)
            assertEquals(InstallProgress.percent(Step(Phase.CHECK, 8, 8), scanning, false), InstallProgress.percent(Step(Phase.WRITE, 0, 8), scanning, false))
            assertEquals(InstallProgress.percent(Step(Phase.WRITE, 8, 8), scanning, false), InstallProgress.percent(Step(Phase.VERIFY, 0, 8), scanning, false))
        }
    }

    @Test fun withARereadTheFourSharesAlsoAddUpToOneHundred() {
        for (scanning in listOf(true, false)) {
            assertEquals(100, InstallProgress.percent(Step(Phase.REREAD, 8, 8), scanning, rereads = true))
            assertEquals(InstallProgress.percent(Step(Phase.VERIFY, 8, 8), scanning), InstallProgress.percent(Step(Phase.REREAD, 0, 8), scanning))
            // dropping the reread only makes the earlier phases bigger
            assertTrue(InstallProgress.percent(Step(Phase.CHECK, 8, 8), scanning, false) >= InstallProgress.percent(Step(Phase.CHECK, 8, 8), scanning, true))
        }
    }

    @Test fun anInstallWithoutRereadNeverReportsTheRereadPhaseAndEndsAtOneHundred() {
        // scanning (no slot, no hint) and a forced slot with a hint: both already hold the table, so nothing is read afterwards
        for (scanning in listOf(true, false)) {
            val b = MockBand(mutableMapOf("/user/hub/a00.f3x" to f3xFile("Counter", seed = 2)))
            val files = BandFiles(b.input, b.output) { }
            val hint = if (scanning) null else BandInstall.list(files, { })
            val seen = ArrayList<Step>()
            BandApps.installAndList(files, f3xFile("Counter", seed = 4), if (scanning) null else 0, false, { }, hint = hint, reread = false) { seen += it }
            assertEquals(listOf(Phase.CHECK, Phase.WRITE, Phase.VERIFY), seen.map { it.phase }.distinct())
            val pct = seen.map { InstallProgress.percent(it, scanning, rereads = false) }
            assertEquals(pct, pct.sorted()); assertEquals(100, pct.last())
        }
    }
}
