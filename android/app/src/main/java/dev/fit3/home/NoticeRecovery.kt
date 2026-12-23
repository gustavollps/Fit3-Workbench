package dev.fit3.home

import android.app.NotificationManager
import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.ComponentName
import android.content.Context
import android.os.SystemClock
import android.util.Log

/** Phone-side health only: Android cannot establish whether Galaxy Wearable delivered a notice to the band. */
object NoticeRecovery {
    enum class Health { DISABLED, BLOCKED, MISSING, ACTIVE }
    private const val PERIODIC_JOB = 124
    internal const val RETRY_JOB = 125
    private const val RETRY_MS = 60_000L
    private const val PERIOD_MS = 15 * 60_000L

    fun classify(wanted: Boolean, enabled: Boolean, channelEnabled: Boolean, present: Boolean): Health = when {
        !wanted -> Health.DISABLED
        !enabled || !channelEnabled -> Health.BLOCKED
        present -> Health.ACTIVE
        else -> Health.MISSING
    }

    private fun health(context: Context, wanted: Boolean, channel: String, id: Int): Health {
        val manager = context.getSystemService(NotificationManager::class.java)
        val ch = manager.getNotificationChannel(channel)
        val groupBlocked = if (android.os.Build.VERSION.SDK_INT >= 28 && ch?.group != null)
            manager.getNotificationChannelGroup(ch.group)?.isBlocked == true else false
        val channelEnabled = ch?.importance != NotificationManager.IMPORTANCE_NONE && !groupBlocked
        return classify(wanted, manager.areNotificationsEnabled(), channelEnabled,
            manager.activeNotifications.any { it.id == id && it.tag == null })
    }
    fun health(context: Context): Health = health(context, Notifications.active(context), Notifications.CHANNEL, 1)
    private fun gpsHealth(context: Context): Health = health(context, PosFeedJob.running, GpsNotice.CHANNEL, GpsNotice.ID)

    /** Reconcile on app entry and system callbacks; only replace missing notices, never update a live one. */
    @Synchronized fun reconcile(context: Context, fromRetry: Boolean = false): Boolean {
        val app = context.applicationContext
        ensureMonitor(app)
        var retry = false
        // Health check of the fast-command service: restart it when the setting is on and it is not running (only when Android allows).
        runCatching { BleListenService.ensureRunning(app) }
        synchronized(Notifications) {
            // Opt-in legacy notice: remove a copy left from before it was off by default.
            if (!Notifications.active(app)) runCatching { app.getSystemService(NotificationManager::class.java).cancel(1) }
            if (health(app) == Health.MISSING) {
                if (Notifications.claimRestore(app, SystemClock.elapsedRealtime())) {
                    runCatching { Notifications.show(app) }.onFailure { Log.w("NoticeRecovery", "Cannot restore link notification", it); retry = true }
                    if (health(app) == Health.MISSING) retry = true
                } else retry = true
            }
        }
        if (gpsHealth(app) == Health.MISSING) {
            if (GpsNotice.claimRestore(app, SystemClock.elapsedRealtime())) {
                runCatching { GpsNotice.show(app) }.onFailure { Log.w("NoticeRecovery", "Cannot restore GPS notification", it); retry = true }
                if (gpsHealth(app) == Health.MISSING) retry = true
            } else retry = true
        }
        if (retry && !fromRetry) scheduleRetry(app)
        return retry
    }

    /** Mark the feed stopped and remove its notice while excluding concurrent recovery. */
    @Synchronized fun stopGps(context: Context, cancel: Boolean) {
        PosFeedJob.update(false, cancel = cancel)
        runCatching { GpsNotice.cancel(context) }
        reconcile(context)
    }

    internal fun rescheduleRunningJob(fromRetry: Boolean, retry: Boolean) = fromRetry && retry
    private fun scheduler(context: Context) = context.getSystemService(JobScheduler::class.java)
    private fun ensureMonitor(context: Context) {
        val scheduler = scheduler(context)
        if (!Notifications.active(context) && !PosFeedJob.running && !BleListenService.enabled(context)) {
            scheduler.cancel(PERIODIC_JOB); scheduler.cancel(RETRY_JOB); return
        }
        if (scheduler.getPendingJob(PERIODIC_JOB) == null) {
            val job = JobInfo.Builder(PERIODIC_JOB, ComponentName(context, NoticeRecoveryJob::class.java))
                .setPeriodic(PERIOD_MS).setPersisted(true).build()
            if (scheduler.schedule(job) != JobScheduler.RESULT_SUCCESS) Log.w("NoticeRecovery", "Could not schedule periodic notification check")
        }
    }
    internal fun scheduleRetry(context: Context) {
        val scheduler = scheduler(context)
        if (scheduler.getPendingJob(RETRY_JOB) != null) return
        val job = JobInfo.Builder(RETRY_JOB, ComponentName(context, NoticeRecoveryJob::class.java))
            .setMinimumLatency(RETRY_MS).build()
        if (scheduler.schedule(job) != JobScheduler.RESULT_SUCCESS) Log.w("NoticeRecovery", "Could not schedule notification retry")
    }
}

class NoticeRecoveryJob : JobService() {
    override fun onStartJob(params: JobParameters): Boolean {
        // Completing with reschedule=true uses JobScheduler backoff after a failed retry.
        // The executing job is still pending here, so scheduling the same id would lose the retry.
        Thread({
            val retryJob = params.jobId == NoticeRecovery.RETRY_JOB
            val retry = runCatching { NoticeRecovery.reconcile(this, fromRetry = retryJob) }.getOrElse {
                Log.w("NoticeRecovery", "Notification check failed", it)
                if (!retryJob) NoticeRecovery.scheduleRetry(this)
                true
            }
            jobFinished(params, NoticeRecovery.rescheduleRunningJob(retryJob, retry))
        }, "notice-recovery").start()
        return true
    }
    override fun onStopJob(params: JobParameters) = true
}
