package dev.fit3.home

import android.app.Activity
import android.view.View

/** The Storage tab (bottom bar): the Storage manager card: free-space bars and the folder view ([StorageManagerCard]; docs/storage-manager.md). */
class StorageTab(private val act: Activity, private val ui: Ui) {
    private val manager = StorageManagerCard(act, ui)
    private val title = act.getString(R.string.tab_storage)
    private lateinit var banner: View
    private var pending = true

    fun onUploadPicked(uri: android.net.Uri) = manager.onUploadPicked(uri)
    fun onSavePicked(uri: android.net.Uri) = manager.onSavePicked(uri)
    /** Shows the band folder [p] (reads it from the band). */
    fun openFolder(p: String) = manager.openFolder(p)
    /** Starts the data migration of [app] ([BandMigration]); the band app must be open on the band. */
    fun migrate(app: String, action: BandMigration.Action = BandMigration.Action.MIGRATE) = manager.migrate(app, action)

    /** The companion came to the foreground: the next time the tab is on screen it shows the reminder again. */
    fun onResume(visible: Boolean) { pending = true; if (visible) onShown() }

    /** The tab became visible: show the dismissable reminder once per resume. */
    fun onShown() {
        if (!::banner.isInitialized || !pending) return
        pending = false; banner.visibility = View.VISIBLE
    }

    fun build(): View {
        val (scroll, col) = ui.screen(title, "")
        banner = Banner.make(act, ui, act.getString(R.string.storage_open_banner))
        Banner.insert(ui, col, banner)
        col.addView(manager.build())
        return scroll
    }
}
