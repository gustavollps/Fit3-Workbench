package dev.fit3.home

import android.content.Context

/**
 * A fresh band Music index: asks the band to scan its slots ([MusicTransfer.requestRefresh]) and polls [MusicIndex.PATH] until the index echoes that
 * request ([MusicIndex.awaitFresh]). The band reads its own slots, so the phone reads no song headers. Needs the band's resident Music engine
 * (Music opened once since the band restarted); the Music screen may be closed. The wait shows one steady status ([BandPrepare]).
 */
object MusicIndexFetch {
    /** The [BandLink.use] label of each poll. */
    const val WHO = "Music index"

    /** Null when the band published no matching index within [MusicIndex.FRESH_WAIT_MS]. Throws CancellationException when [cancelled]. */
    fun fresh(ctx: Context, cancelled: () -> Boolean = { false }): MusicIndex.Snapshot? = BandPrepare.during {
        val app = ctx.applicationContext
        val t0 = System.currentTimeMillis()
        val token = MusicTransfer.requestRefresh(app)
        MusicIndex.awaitFresh(token, deadlineMs = MusicIndex.FRESH_WAIT_MS, pause = { Thread.sleep(it) }, cancelled = cancelled, log = MusicTransfer::logHash) {
            BandLink.use(app, timeoutMs = 15_000L, lockWaitMs = 2_000L, who = WHO) { it.read(MusicIndex.PATH, MusicIndex.MAX_BYTES) }
        }.also { snap ->
            MusicTransfer.logHash("fresh index: " + (if (snap == null) "none" else "states " + snap.entries.groupingBy { it.state }.eachCount()) +
                " after ${System.currentTimeMillis() - t0} ms")
            // Pending data migration (BandMigration): while unsettled, the old index file in /user means old data. Best effort, one short read.
            if (snap != null && BandMigration.state(app, BandMigration.MUSIC) == BandMigration.State.UNKNOWN)
                runCatching { BandLink.use(app, timeoutMs = 15_000L, lockWaitMs = 2_000L, who = WHO) { BandMigration.probeMarker(app, BandMigration.MUSIC, it) } }
        }
    }

    /** [fresh], or a [MusicMessages.UserError] telling the user what to do. */
    fun require(ctx: Context, cancelled: () -> Boolean = { false }): MusicIndex.Snapshot =
        fresh(ctx, cancelled) ?: throw (if (bandMusicOutdated(ctx)) MusicMessages.UserError(MusicMessages.INDEX_OUTDATED) else IndexTimeout())

    /** The band's Music app is not the build this companion bundles (an older build publishes no index), judged from the last app table read. */
    private fun bandMusicOutdated(ctx: Context): Boolean = runCatching {
        outdated(BandAppUpdates.load(ctx.applicationContext).index, BandAppsCache.load(ctx.applicationContext)?.table)
    }.getOrDefault(false)

    /** Pure: the table holds a Music app that differs from the bundled entry. Unknown, absent or current is false. */
    fun outdated(index: BandApps.Index, table: List<BandInstall.Slot?>?): Boolean {
        val entry = index.entries.firstOrNull { it.file == MUSIC_FILE } ?: return false
        return BandApps.status(entry, table, index.history[entry.name].orEmpty()).state == BandApps.State.DIFFERENT
    }

    const val MUSIC_FILE = "music_app.f3x"

    /** No fresh index in time; nothing on the band was changed. */
    class IndexTimeout : MusicMessages.UserError(MusicMessages.INDEX_TIMEOUT)
}
