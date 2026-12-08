package dev.fit3.home

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.drawable.Icon

/** The pictures of this app's notifications: the contact image (a green band on a dark disc; the status-bar icon is R.drawable.ic_notification_band). */
object NoticeIcons {
    private const val SIZE = 192
    @Volatile private var cached: Icon? = null
    fun contact(ctx: Context): Icon = cached ?: synchronized(this) {
        cached ?: run {
            val d = checkNotNull(ctx.applicationContext.getDrawable(R.drawable.ic_contact_band))
            val bmp = Bitmap.createBitmap(SIZE, SIZE, Bitmap.Config.ARGB_8888)
            d.setBounds(0, 0, SIZE, SIZE); d.draw(Canvas(bmp))
            Icon.createWithBitmap(bmp).also { cached = it }
        }
    }
}
