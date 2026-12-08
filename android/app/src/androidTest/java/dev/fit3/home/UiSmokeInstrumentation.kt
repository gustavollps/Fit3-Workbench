package dev.fit3.home

import android.app.Activity
import android.app.Instrumentation
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.os.Build
import android.os.Bundle
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import java.io.File
import java.net.URL
import java.net.URLConnection
import java.net.URLStreamHandler
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference

/** Non-actuating native-screen review, explicitly restricted to an isolated emulator. */
class UiSmokeInstrumentation : Instrumentation() {
    private lateinit var args: Bundle
    private var activity: Activity? = null
    private var freeContentBounds: List<Int> = emptyList()
    private var checks = 0
    private val releaseOwner = CountDownLatch(1)
    private var owner: Thread? = null
    private val ownerError = AtomicReference<Throwable?>()
    override fun onCreate(arguments: Bundle?) { args = arguments ?: Bundle(); super.onCreate(arguments); start() }
    override fun onStart() {
        val output = Bundle()
        try {
            check(args.getString("emulatorOnly") == "true")
            check(Build.HARDWARE in listOf("ranchu", "goldfish")) { "Physical devices are forbidden" }
            check(targetContext.getSystemService(android.os.UserManager::class.java).isUserUnlocked)
            URL.setURLStreamHandlerFactory { protocol ->
                if (protocol in listOf("http", "https")) object : URLStreamHandler() {
                    override fun openConnection(url: URL): URLConnection = error("UI review attempted network access")
                } else null
            }
            val visuals = targetContext.assets.list("band-visuals")!!.filter { it.endsWith(".png") }
            val apps = listOf("home_controls", "map_app", "todo", "shortcuts", "sets_timer", "level", "counter", "dice", "tennis", "mars")
            val required = apps.flatMap { listOf("icon_$it.png", "detail_$it.png") } +
                listOf("home_controls", "todo", "shortcuts", "sets_timer", "level").map { "tile_$it.png" } +
                (0..7).map { "scene_$it.png" } + "band_frame.png"
            check(visuals.containsAll(required)) { "Missing illustrations: ${required - visuals.toSet()}" }
            visuals.forEach { name ->
                targetContext.assets.open("band-visuals/$name").use {
                    val image = checkNotNull(BitmapFactory.decodeStream(it)) { "Broken $name" }
                    check(image.width > 0 && image.height > 0); image.recycle()
                }
            }
            checks++
            if (args.getString("fixtures") == "true") {
                val names = org.json.JSONArray(listOf("Home controls", "Map", "To-do", "Shortcuts", "Sets timer", "Level", "Counter", "Dice", "Tennis Score", "Mars Production") + List(6) { org.json.JSONObject.NULL })
                targetContext.getSharedPreferences("tiles", 0).edit().putString("names", names.toString())
                    .putString("selection", "0,2,255,255,255").putBoolean("dirty", false).commit()
                targetContext.getSharedPreferences("shortcuts", 0).edit().putString("names", names.toString())
                    .putString("selection", "0,1,2,4,5,6,7,8").putBoolean("dirty", false).commit()
            }
            activity = startActivitySync(Intent(targetContext, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
            waitForIdleSync()
            verify("band hub") { visibleText("Galaxy Fit3") }
            verify("free link hides global banner") { freeContentBounds = contentBounds(); banner().visibility == View.GONE }
            holdLinkWithoutDevice()
            verifyBanner("band hub")
            capture("band")
            click("Map")
            verify("map") { visibleText(targetContext.getString(R.string.map_title)) }
            verifyBanner("map")
            capture("map")
            click("To-do")
            val todoDeadline = android.os.SystemClock.uptimeMillis() + 5000
            var todoVisible = false
            while (!todoVisible && android.os.SystemClock.uptimeMillis() < todoDeadline) {
                runOnMainSync { todoVisible = visibleText(targetContext.getString(R.string.lists_title)) }
                if (!todoVisible) android.os.SystemClock.sleep(50)
            }
            verify("todo") { visibleText(targetContext.getString(R.string.lists_title)) }
            verifyBanner("todo")
            capture("todo")
            click("Home")
            verify("home") { visibleText(targetContext.getString(R.string.home_title)) }
            verifyBanner("home")
            capture("home")
            click("Band")
            verify("band hub again") { visibleText("Galaxy Fit3") }
            for (section in listOf("Tiles", "Shortcuts", "Band apps", "Settings")) {
                click("$section ›")
                verify(section) { visibleText(section) }
                verifyBanner(section)
                capture(section.lowercase().replace(' ', '-'))
                if (section == "Tiles" || section == "Shortcuts") {
                    runOnMainSync { activity!!.onBackPressed() }; waitForIdleSync()
                    click("$section ›")
                    verify("reopen $section") { visibleText(section) }
                }
                if (section == "Band apps") {
                    click("Home controls")
                    verify("app detail") { visibleText("Home controls") }
                    verifyBanner("app detail")
                    capture("app-detail")
                    runOnMainSync { activity!!.onBackPressed() }; waitForIdleSync()
                    verify("app catalog back") { visibleText("Band apps") }
                }
                runOnMainSync { activity!!.onBackPressed() }
                waitForIdleSync()
            }
            releaseOwner.countDown()
            owner!!.join(2000)
            check(!owner!!.isAlive) { "Fake link holder failed to release" }
            ownerError.get()?.let { throw it }
            waitForIdleSync()
            verify("released link hides global banner without moving content") { banner().visibility == View.GONE && contentBounds() == freeContentBounds }
            verify("no scene dispatch") {
                targetContext.getSharedPreferences("scene-dispatch", 0).all.isEmpty() &&
                    targetContext.getSharedPreferences("queue", 0).all.isEmpty()
            }
            output.putString("stream", "\nUI_SMOKE_PASS $checks checks; screens captured; zero scene dispatch.\n")
            finish(Activity.RESULT_OK, output)
        } catch (e: Throwable) {
            output.putString("stream", "\nUI_SMOKE_FAIL after $checks checks: ${e.stackTraceToString()}\n")
            finish(Activity.RESULT_CANCELED, output)
        } finally {
            releaseOwner.countDown()
            owner?.join(2000)
            activity?.let { runOnMainSync { it.finish() } }
        }
    }
    private fun banner() = activity!!.window.decorView.findViewWithTag<TextView>("band-link-overlay")
        ?: error("Global band link banner missing")

    private fun contentBounds(): List<Int> {
        val appRoot = (banner().parent as ViewGroup).getChildAt(0) as ViewGroup
        val content = appRoot.getChildAt(0)
        val point = IntArray(2)
        content.getLocationOnScreen(point)
        return listOf(point[0], point[1], content.width, content.height, appRoot.paddingTop)
    }

    private fun verifyBanner(screen: String) = verify("single-line global banner on $screen") {
        banner().let { it.isShown && it.maxLines == 1 && it.text.contains("UI overlay test") && contentBounds() == freeContentBounds }
    }

    /** Exercise actual gate listeners/lifecycle without creating a Bluetooth session or a BandFiles instance. */
    private fun holdLinkWithoutDevice() {
        @Suppress("UNCHECKED_CAST")
        val gate = BandLink::class.java.getDeclaredField("gate").apply { isAccessible = true }
            .get(null) as LinkGate<BandFiles>
        val started = CountDownLatch(1)
        owner = Thread {
            try {
                gate.run("UI overlay test", 1000, false, false, null, { _ ->
                    started.countDown()
                    check(releaseOwner.await(90, TimeUnit.SECONDS)) { "Fake owner timed out" }
                }, { })
            } catch (e: Throwable) { ownerError.set(e); started.countDown() }
        }.also { it.start() }
        check(started.await(3, TimeUnit.SECONDS)) { "Fake link owner did not start" }
        ownerError.get()?.let { throw it }
        waitForIdleSync()
    }
    private fun views(root: View): List<View> = listOf(root) + if (root is ViewGroup)
        (0 until root.childCount).flatMap { views(root.getChildAt(it)) } else emptyList()
    private fun visibleText(text: String) = views(activity!!.window.decorView).any { it.isShown && it is TextView && it.text.toString() == text }
    private fun click(text: String) {
        runOnMainSync {
            val label = views(activity!!.window.decorView).firstOrNull { it.isShown && it is TextView && it.text.toString() == text }
                ?: error("Missing $text")
            var target = label
            while (!target.isClickable) target = target.parent as? View ?: error("Not clickable: $text")
            check(target.isEnabled && target.performClick()) { "Disabled $text" }
        }
        waitForIdleSync()
    }
    private fun verify(name: String, test: () -> Boolean) {
        runOnMainSync { check(test()) { name } }
        checks++
        sendStatus(0, Bundle().apply { putString("stream", "PASS $name\n") })
    }
    private fun capture(name: String) {
        waitForIdleSync()
        val bitmap = checkNotNull(uiAutomation.takeScreenshot())
        File(targetContext.getExternalFilesDir(null), "ui-${args.getString("size", "default")}-$name.png")
            .outputStream().use { check(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
        bitmap.recycle()
    }
}
