package dev.fit3.home

import android.app.Activity
import android.view.View
import android.widget.TextView

/**
 * Band app maker (Maker edition only). For now: the in-process self-test of the emulator core, which loads libunicorn.so inside this app
 * and runs Cortex-M4 Thumb code from RAM, to measure whether the JIT works under an app's SELinux context and W^X rules.
 */
class MakerTab(private val act: Activity, private val ui: Ui) {
    fun build(): View {
        val (scroll, col) = ui.screen("Maker", "Build band apps from an idea")
        val result: TextView = ui.muted("Not run yet.")
        col.addView(ui.card(
            ui.heading("Emulator core"),
            ui.muted("Runs 150 million Thumb-2 instructions in the emulator library inside this app."),
            ui.primary("Run self-test") {
                result.text = "Running…"
                Thread {
                    val text = try { NativeMaker.selfTest() } catch (e: Throwable) { "FAILED: $e" }
                    act.runOnUiThread { result.text = text }
                }.start()
            },
            result))
        return scroll
    }
}
