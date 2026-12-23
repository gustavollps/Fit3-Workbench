package dev.fit3.home

import android.view.View

/** The Maker edition's tab, on the right of the bottom bar (see MainActivity.TAB_EDITION). */
object EditionTab {
    val LABEL = R.string.tab_maker
    val ICON = R.drawable.ic_nav_maker
    fun build(act: android.app.Activity, ui: Ui): View? = MakerTab(act, ui).build()
}
