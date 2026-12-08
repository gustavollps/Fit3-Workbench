package dev.fit3.home

import android.app.Activity
import android.app.Instrumentation
import android.app.Notification
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.RemoteInput
import android.app.job.JobScheduler
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.Xml
import java.io.File
import java.net.URL
import java.net.URLConnection
import java.net.URLStreamHandler
import java.util.UUID
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

/** Framework-only emulator integration: real notification PendingIntent -> private receiver. */
class SafePingInstrumentation : Instrumentation() {
    private lateinit var arguments: Bundle
    private lateinit var app: Context
    private val networkOpens = AtomicInteger()
    private var completed = 0
    override fun onCreate(arguments: Bundle?) {
        this.arguments = arguments ?: Bundle()
        super.onCreate(arguments)
        start()
    }
    override fun onStart() {
        val output = Bundle()
        try {
            check(arguments.getString("emulatorOnly") == "true") { "Explicit emulator-only opt-in required" }
            check(Build.HARDWARE == "ranchu" || Build.HARDWARE == "goldfish") { "Refusing to run on a physical device" }
            app = targetContext
            awaitUserUnlocked()
            // No application HTTP call may even open a connection in this suite.
            URL.setURLStreamHandlerFactory { protocol ->
                if (protocol == "https" || protocol == "http") object : URLStreamHandler() {
                    override fun openConnection(url: URL): URLConnection {
                        networkOpens.incrementAndGet()
                        throw java.io.IOException("Unexpected network attempt in non-actuating harness")
                    }
                } else null
            }
            runCase("current_cloud_settings_and_command_names_roundtrip") {
                val store = SettingsStore(app)
                val labels = listOf("A", "B", "C", "D", "E", "F", "G", "OFF")
                store.saveLabels(labels)
                val settings = checkNotNull(store.load())
                check(settings.labels == labels)
                check(settings.cloud == fakeCloud())
                check(store.load() == settings)
            }
            runCase("valid_real_pending_intent_and_durable_receipt") {
                val action = post()
                deliver(action, "PING")
                check(prefs().getLong("receipt_count", 0) == 1L)
                check(receiptsOnDisk() == 1L) { "Receipt missing from durable XML" }
                check(BandProof.status(app).contains("Origin unverified"))
            }
            runCase("invalid_text_with_valid_scene_payload_rejected") { deliver(post(), "KITCHEN"); noReceipt() }
            runCase("missing_safe_results_with_valid_scene_payload_rejected") { deliver(post(), null); noReceipt() }
            runCase("wrong_session_nonce_rejected") {
                val action = post()
                check(prefs().edit().putString("active_nonce", UUID.randomUUID().toString()).commit())
                deliver(action, "PING"); noReceipt()
            }
            runCase("expired_session_rejected") {
                val action = post()
                check(prefs().edit().putLong("posted_elapsed", SystemClock.elapsedRealtime() - 600_001).commit())
                deliver(action, "PING"); noReceipt()
            }
            runCase("future_elapsed_timestamp_rejected") {
                val action = post()
                check(prefs().edit().putLong("posted_elapsed", SystemClock.elapsedRealtime() + 60_000).commit())
                deliver(action, "PING"); noReceipt()
            }
            runCase("superseded_notification_pending_intent_canceled") {
                val old = post()
                post()
                var canceled = false
                try { deliver(old, "PING") } catch (_: PendingIntent.CanceledException) { canceled = true }
                check(canceled) { "Old notification action remained valid" }
                noReceipt()
            }
            output.putString("stream", "\nSAFE_PING_HARNESS_PASS $completed tests; real PendingIntent RemoteInput delivery; zero scene jobs/admissions/dispatches/network opens; origin unverified.\n")
            finish(Activity.RESULT_OK, output)
        } catch (failure: Throwable) {
            output.putString("stream", "\nSAFE_PING_HARNESS_FAIL after $completed tests: ${failure.javaClass.simpleName}: ${failure.message}\n")
            finish(Activity.RESULT_CANCELED, output)
        } finally {
            if (::app.isInitialized) {
                app.getSystemService(NotificationManager::class.java).cancelAll()
                app.getSystemService(JobScheduler::class.java).cancelAll()
                listOf("band-proof", "queue", "scene-dispatch", "settings").forEach { app.getSharedPreferences(it, Context.MODE_PRIVATE).edit().clear().commit() }
            }
        }
    }
    private fun awaitUserUnlocked() {
        val manager = app.getSystemService(android.os.UserManager::class.java)
        if (manager.isUserUnlocked) return
        val ready = CountDownLatch(1)
        val receiver = object : android.content.BroadcastReceiver() {
            override fun onReceive(context: Context, intent: Intent) { ready.countDown() }
        }
        val filter = android.content.IntentFilter(Intent.ACTION_USER_UNLOCKED)
        if (Build.VERSION.SDK_INT >= 33) app.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED)
        else app.registerReceiver(receiver, filter)
        try {
            check(manager.isUserUnlocked || ready.await(30, TimeUnit.SECONDS)) { "Emulator user remained locked" }
            check(manager.isUserUnlocked) { "Credential storage unavailable after unlock event" }
        } finally { app.unregisterReceiver(receiver) }
    }
    private fun fakeCloud() = CloudConfig("us", "emulatorFakeAccessId", "emulatorFakeSecretNotReal000000",
        CloudConfig.SCENE_KEYS.associateWith { CloudScene("home1", "scene_$it", "0".repeat(64), "Fake $it") })
    private fun prefs() = app.getSharedPreferences("band-proof", Context.MODE_PRIVATE)
    private fun runCase(name: String, block: () -> Unit) {
        app.getSystemService(NotificationManager::class.java).cancelAll()
        app.getSystemService(JobScheduler::class.java).cancelAll()
        listOf("band-proof", "queue", "scene-dispatch", "settings").forEach { check(app.getSharedPreferences(it, Context.MODE_PRIVATE).edit().clear().commit()) }
        // Valid fake settings ensure an accidental scene-parser fall-through is detectable.
        SettingsStore(app).saveCloud(fakeCloud())
        block()
        check(app.getSharedPreferences("queue", Context.MODE_PRIVATE).all.isEmpty()) { "$name admitted scene work" }
        check(app.getSharedPreferences("scene-dispatch", Context.MODE_PRIVATE).all.isEmpty()) { "$name persisted scene dispatch" }
        check(app.getSystemService(JobScheduler::class.java).allPendingJobs.none { it.id == 123 }) { "$name scheduled scene job" }
        check(networkOpens.get() == 0) { "$name opened application HTTP transport" }
        completed++
        sendStatus(0, Bundle().apply { putString("stream", "PASS $name\n") })
    }
    private fun post(): Notification.Action {
        BandProof.post(app)
        val expected = PendingIntent.getBroadcast(app, 2, Intent(app, ReplyReceiver::class.java).setAction(BandProof.ACTION), PendingIntent.FLAG_NO_CREATE or PendingIntent.FLAG_MUTABLE)
        check(expected != null)
        val published = CountDownLatch(1)
        val result = java.util.concurrent.atomic.AtomicReference<Notification.Action>()
        val deadline = SystemClock.uptimeMillis() + 3000
        val handler = Handler(Looper.getMainLooper())
        handler.post(object : Runnable {
            override fun run() {
                val action = app.getSystemService(NotificationManager::class.java).activeNotifications
                    .firstOrNull { it.id == 2 }?.notification?.actions?.singleOrNull()
                if (action != null && action.actionIntent == expected) {
                    result.set(action)
                    published.countDown()
                } else if (SystemClock.uptimeMillis() >= deadline) published.countDown()
                else handler.postDelayed(this, 20)
            }
        })
        check(published.await(4, TimeUnit.SECONDS)) { "Notification publication callback timed out" }
        return checkNotNull(result.get()) { "Current notification PendingIntent was not published" }
            .also { check(it.remoteInputs.single().resultKey == "safe_ping") }
    }
    private fun deliver(action: Notification.Action, reply: String?) {
        val fillIn = Intent()
        // A valid scene command piggybacks every attempt: safe ACTION must always return early.
        val input = RemoteInput.Builder(Notifications.REPLY).build()
        val values = Bundle().apply {
            putCharSequence(Notifications.REPLY, "KITCHEN")
            if (reply != null) putCharSequence("safe_ping", reply)
        }
        RemoteInput.addResultsToIntent(action.remoteInputs + input, fillIn, values)
        val finished = CountDownLatch(1)
        action.actionIntent.send(app, 0, fillIn, { _, _, _, _, _ -> finished.countDown() }, Handler(Looper.getMainLooper()))
        check(finished.await(5, TimeUnit.SECONDS)) { "PendingIntent delivery callback timed out" }
        waitForIdleSync()
    }
    private fun noReceipt() { check(prefs().getLong("receipt_count", 0) == 0L) { "Rejected input saved a receipt" } }
    private fun receiptsOnDisk(): Long {
        val file = File(app.applicationInfo.dataDir, "shared_prefs/band-proof.xml")
        file.inputStream().use { input ->
            val parser = Xml.newPullParser().apply { setInput(input, "UTF-8") }
            while (parser.eventType != org.xmlpull.v1.XmlPullParser.END_DOCUMENT) {
                if (parser.eventType == org.xmlpull.v1.XmlPullParser.START_TAG && parser.name == "long" && parser.getAttributeValue(null, "name") == "receipt_count") return parser.getAttributeValue(null, "value").toLong()
                parser.next()
            }
        }
        return 0
    }
}
