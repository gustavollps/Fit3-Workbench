package dev.fit3.home

import java.util.concurrent.SynchronousQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit

object Execution {
    // Reject while busy: no stale queued switch commands or unbounded broadcast lifetime.
    val worker = ThreadPoolExecutor(0, 1, 20, TimeUnit.SECONDS, SynchronousQueue())
}
