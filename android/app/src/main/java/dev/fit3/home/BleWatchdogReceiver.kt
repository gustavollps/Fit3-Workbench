package dev.fit3.home

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/** Allow-while-idle alarm target of [BleListenService]: restarts the service if the process was killed, or reconnects a down link, and re-arms. */
class BleWatchdogReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) { BleListenService.watchdogTick(context.applicationContext) }
}
