package dev.fit3.home

import org.junit.Assert.*
import org.junit.Test

class GpsDiagnosticsTest {
    private val withFused = listOf("passive", "gps", "network", "fused")

    @Test fun android12UsesFusedAndGps() = assertEquals(listOf("fused", "gps"), GpsDiagnostics.chooseProviders(31, withFused, fine = true))

    @Test fun android12WithoutPreciseSkipsGps() = assertEquals(listOf("fused"), GpsDiagnostics.chooseProviders(34, withFused, fine = false))

    @Test fun olderAndroidFallsBackToNetworkAndGps() {
        assertEquals(listOf("network", "gps"), GpsDiagnostics.chooseProviders(30, withFused, fine = true))   // a "fused" entry before API 31 is not the platform one
        assertEquals(listOf("network"), GpsDiagnostics.chooseProviders(29, withFused, fine = false))
    }

    @Test fun android12WithoutFusedFallsBack() = assertEquals(listOf("network", "gps"), GpsDiagnostics.chooseProviders(33, listOf("passive", "gps", "network"), fine = true))

    @Test fun missingProvidersAreDropped() = assertEquals(emptyList<String>(), GpsDiagnostics.chooseProviders(34, listOf("passive"), fine = true))
}
