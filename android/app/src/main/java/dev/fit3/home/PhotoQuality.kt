package dev.fit3.home

import android.content.Context

/** Desired JPEG quality; encoding may lower it to meet the band's bounded file size. */
object PhotoQuality {
    const val MIN = 5
    const val MAX = 100
    private const val PREFS = "photo-quality"
    private const val KEY = "quality"

    fun get(context: Context): Int = context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        .getInt(KEY, PhotoFrame.JPEG_DEFAULT_QUALITY).coerceIn(MIN, MAX)
    fun set(context: Context, quality: Int) {
        context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putInt(KEY, quality.coerceIn(MIN, MAX)).apply()
    }
}
