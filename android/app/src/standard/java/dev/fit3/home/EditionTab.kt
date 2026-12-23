package dev.fit3.home

import android.view.View

/** The standard companion has no extra tab. The Maker edition (gradle -Pfit3Maker, src/maker) replaces this file with its own EditionTab.kt. */
object EditionTab {
    const val LABEL = 0
    const val ICON = 0
    fun build(act: android.app.Activity, ui: Ui): View? = null
}
