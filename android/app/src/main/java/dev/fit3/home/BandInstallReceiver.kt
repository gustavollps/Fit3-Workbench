package dev.fit3.home

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/**
 * Status of remote band tasks for scripts/band-install, answered at once from [BandInstallService]'s saved log (no band access):
 * `am broadcast -a dev.fit3.home.action.BAND_STATUS [--es task <id>]` -> result 0 and data = [TaskRecord.text], or result 1 when unknown.
 * `--es holder query` instead answers who holds the band link (no band access, works while the position feed holds it).
 * `--es app query` answers "open" or "skip": whether the script should bring the companion screen up (AppOpenPolicy).
 * `--es session end` instead marks the PC session ended (the app's PC connection indicator goes idle at once).
 * Guarded in the manifest by android.permission.DUMP (the adb shell has it).
 */
class BandInstallReceiver : BroadcastReceiver() {
    companion object { const val STATUS = "dev.fit3.home.action.BAND_STATUS" }
    // `--es holder query`: who holds the band link (read only, no band traffic): result 0 and data = "free" or "held label=... since=<epoch ms> text=...".

    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != STATUS) return
        if (intent.getStringExtra("session") == "end") { BandInstallService.endSession(context); setResult(0, "session ended", null); return }
        BandInstallService.touch(context)
        if (intent.getStringExtra("app") != null) { setResult(0, if (AppOpenPolicy.decide(context)) "open" else "skip", null); return }   // see AppOpenPolicy
        if (intent.getStringExtra("holder") != null) {
            val h = BandLink.holder
            setResult(0, if (h == null) "free" else "held label=${h.label} since=${h.sinceMs} ${BandLink.statusLine()}", null); return
        }
        val task = intent.getStringExtra("task")
        val r = BandInstallService.log(context).status(task, BandInstallService.activeTasks())
        if (r == null) setResult(1, "unknown task: ${task ?: "(none yet)"}", null) else setResult(0, r.text(), null)
    }
}
