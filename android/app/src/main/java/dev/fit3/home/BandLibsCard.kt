package dev.fit3.home

import android.app.Activity
import android.view.View
import java.text.DateFormat
import java.util.Date

/**
 * Settings card "Libraries / services": the libraries and services this project keeps on the band outside the Hub ([BandLibs.CATALOG]).
 * Read only, no band traffic and no install button: each line shows the last verified push from this phone (what the companion wrote and read back),
 * which is not the band's live state. The only route to push is `scripts/band-install push` (docs/install.md).
 */
class BandLibsCard(private val act: Activity, private val ui: Ui) {
    fun build(): View {
        val records = BandLibs.store(act).all()
        val views = ArrayList<View>()
        views += ui.muted(act.getString(R.string.libs_body))
        for (lib in BandLibs.CATALOG) {
            val r = records[lib.id]
            val head = lib.label + if (lib.testData) " (${act.getString(R.string.libs_test_data)})" else ""
            views += ui.text(head, 15f, bold = true).apply { setPadding(0, ui.dp(12), 0, 0) }
            views += ui.text(if (r == null) act.getString(R.string.libs_none)
                else act.getString(R.string.libs_record, DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT).format(Date(r.at))), 14f,
                ui.color(if (r == null) R.color.text_secondary else R.color.success))
            views += ui.text(if (r == null) act.getString(R.string.libs_detail_none, lib.purpose, lib.path)
                else act.getString(R.string.libs_detail, lib.purpose, lib.path, r.size, r.sha256.take(12)), 12f, ui.color(R.color.text_secondary))
        }
        val section = ui.sectionCollapsible(act.getString(R.string.libs_summary, BandLibs.CATALOG.size), *views.toTypedArray())
        section.view.contentDescription = act.getString(R.string.libs_title)
        return ui.sectionCard(section)
    }
}
