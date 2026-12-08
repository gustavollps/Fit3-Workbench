package dev.fit3.home

import android.content.Context
import java.util.concurrent.CopyOnWriteArrayList

/**
 * Probe for the live position feed: holds ONE band session and rewrites a 16-byte position file once a second,
 * to see whether the band's file service stays up over minutes and what a write costs. The band side is the existing
 * map_probe app, which reads [PATH] once a second and logs every new `POS1` sequence number.
 * Record: "POS1", u32 sequence, i32 x (m), i32 y (m), all little-endian. Replays a slow circle, no GPS.
 */
object PosProbe {
    const val PATH = "/user/mapprobe.pos"
    const val LOG_PATH = "/user/mapprobe.txt"

    fun record(seq: Int, xM: Int, yM: Int): ByteArray {
        val b = java.nio.ByteBuffer.allocate(16).order(java.nio.ByteOrder.LITTLE_ENDIAN)
        b.put("POS1".toByteArray(Charsets.ISO_8859_1)).putInt(seq).putInt(xM).putInt(yM)
        return b.array()
    }

    /** A circle of 400 m radius around the origin, one lap in 10 minutes. */
    fun circle(seq: Int): Pair<Int, Int> { val a = seq * 2 * Math.PI / 600.0; return Pair((400 * Math.cos(a)).toInt(), (400 * Math.sin(a)).toInt()) }

    class Report(val sent: Int, val planned: Int, val failure: String?, val minMs: Long, val avgMs: Long, val maxMs: Long, val late: Int,
                 val readbacks: Int, val readbackBad: Int, val elapsedMs: Long, val cancelled: Boolean, val bandLog: String?) {
        fun text(): String = buildString {
            append(if (failure != null) "STOPPED after $sent of $planned writes: $failure\n" else if (cancelled) "Cancelled after $sent of $planned writes.\n" else "Done: $sent of $planned writes, no failure.\n")
            append("Write time ms: min $minMs, avg $avgMs, max $maxMs; $late over the 1 s period.\n")
            append("Read-backs: $readbacks, mismatches $readbackBad. Elapsed ${elapsedMs / 1000} s.")
            if (bandLog != null) append("\nBand log (tail):\n").append(bandLog)
        }
    }

    /** One session's worth of writes. [pause] and [clock] are injectable for tests; [progress] gets a short status line. Never throws for band errors: they end the run and are reported. */
    fun run(files: BandFiles, seconds: Int, periodMs: Long = 1000, readbackEvery: Int = 10, clock: () -> Long = { System.nanoTime() / 1_000_000 },
            pause: (Long) -> Unit = { Thread.sleep(it) }, cancelled: () -> Boolean = { false }, progress: (String) -> Unit = {},
            countProgress: (Int, Int) -> Unit = { _, _ -> }): Report {
        val t0 = clock(); var sent = 0; var failure: String? = null; var sum = 0L; var min = Long.MAX_VALUE; var max = 0L; var late = 0; var rb = 0; var rbBad = 0
        var seq = 0
        while (seq < seconds && !cancelled()) {
            val due = t0 + seq * periodMs
            val wait = due - clock(); if (wait > 0) pause(wait)
            seq++
            val (x, y) = circle(seq); val rec = record(seq, x, y)
            val w0 = clock()
            try {
                files.write(PATH, rec)
                val ms = clock() - w0
                sent++; sum += ms; if (ms < min) min = ms; if (ms > max) max = ms; if (ms > periodMs) late++
                if (readbackEvery > 0 && seq % readbackEvery == 0) { rb++; if (files.read(PATH)?.contentEquals(rec) != true) rbBad++ }
            } catch (e: Exception) { failure = "${e.javaClass.simpleName}: ${e.message} (write ${seq}, ${(clock() - t0) / 1000} s in)"; break }
            progress("Write $seq of $seconds, last ${clock() - w0} ms")
            countProgress(sent, seconds)
        }
        var tail: String? = null
        if (failure == null) try { tail = files.read(LOG_PATH, 64 * 1024)?.let { String(it, Charsets.ISO_8859_1).takeLast(600) } ?: "(no $LOG_PATH on the band)" } catch (e: Exception) { tail = "(could not read the band log: ${e.message})" }
        return Report(sent, seconds, failure, if (sent == 0) 0 else min, if (sent == 0) 0 else sum / sent, max, late, rb, rbBad, clock() - t0, failure == null && sent < seconds, tail)
    }
}

/** Runs [PosProbe] in the process so a rotation does not lose it. Listeners run on the worker thread. */
object PosProbeJob {
    @Volatile var running = false; private set
    @Volatile var text = ""; private set
    @Volatile private var cancel = false
    val listeners = CopyOnWriteArrayList<() -> Unit>()
    private fun set(r: Boolean, t: String) { running = r; text = t; listeners.forEach { runCatching { it() } } }
    fun stop() { cancel = true }

    @Synchronized fun start(ctx: Context, seconds: Int) {
        if (running) return
        val app = ctx.applicationContext; cancel = false
        set(true, "Connecting to the band ...")
        Thread({
            try {
                val rep = BandLink.use(app, timeoutMs = (seconds + 180) * 1000L, who = "Position probe") { f ->
                    PosProbe.run(f, seconds, cancelled = { cancel }, progress = { set(true, it) },
                        countProgress = { done, total -> if (total > 0) BandLink.reportProgress((done.toLong() * 100 / total).toInt().coerceAtMost(99)) })
                }
                set(false, rep.text())
            } catch (e: Exception) { set(false, "Failed before or while connecting: ${e.javaClass.simpleName}: ${e.message}") }
        }, "pos-probe").start()
    }
}
