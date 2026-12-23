package dev.fit3.home

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.content.Context
import android.os.SystemClock

/** One-shot check that this phone can use the band's file service while it is bonded: reads the To-do marks file (TodoFile.SAV_PATH), writes /user/probe.tmp and reads it back. Touches no other file. */
object BandProbe {
    private val PAYLOAD = "fit3 probe 1".toByteArray()

    /** Bonded band candidates, best first: names starting with "Galaxy Fit3". Needs BLUETOOTH_CONNECT. */
    @SuppressLint("MissingPermission")
    fun bands(context: Context): List<BluetoothDevice> =
        (context.getSystemService(BluetoothManager::class.java).adapter?.bondedDevices ?: emptySet())
            .filter { (it.name ?: "").startsWith("Galaxy Fit3") }.sortedBy { it.address }

    /** Runs the probe; returns the lines to show. Blocking: call from a worker. */
    @SuppressLint("MissingPermission")
    fun run(context: Context): List<String> {
        val lines = ArrayList<String>()
        val adapter = context.getSystemService(BluetoothManager::class.java).adapter
        if (adapter == null || !adapter.isEnabled) return listOf("Bluetooth is off.")
        val devices = bands(context)
        if (devices.isEmpty()) return listOf("No bonded \"Galaxy Fit3\" found (bonded: ${adapter.bondedDevices.joinToString { it.name ?: "?" }}).")
        val device = devices[0]
        lines += "Band: ${device.name} ${device.address}" + if (devices.size > 1) " (+${devices.size - 1} more)" else ""
        val t0 = SystemClock.elapsedRealtime()
        fun at() = "%.1fs".format((SystemClock.elapsedRealtime() - t0) / 1000.0)
        try {
            BandLink.use(context, who = "Band file probe") { files ->
                lines += "Connected (${at()})."
                val sav = files.read(TodoFile.SAV_PATH, progress = BandLink.rangeCallback(0, 25))
                lines += "Read ${TodoFile.SAV_PATH}: " + (sav?.let { "${it.size} bytes" } ?: "no file") + " (${at()})."
                files.write("/user/probe.tmp", PAYLOAD, BandLink.rangeCallback(25, 50)); lines += "Wrote /user/probe.tmp (${at()})."
                val back = files.read("/user/probe.tmp", progress = BandLink.rangeCallback(50, 100))
                lines += if (back != null && back.contentEquals(PAYLOAD)) "Read back identical (${at()}). File service works from this phone." else "Read back DIFFERENT: ${back?.size} bytes."
            }
        } catch (e: Exception) {
            lines += "Failed after ${at()}: ${e.javaClass.simpleName}: ${e.message}"
        }
        return lines
    }
}
