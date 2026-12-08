package dev.fit3.home

import android.app.Activity
import android.app.Instrumentation
import android.net.Uri
import android.os.Build
import android.os.Bundle
import java.io.File

/** Tests the actual Android decoder and bundled native encoder; never runs on a physical device. */
class MusicInstrumentation : Instrumentation() {
    private var args = Bundle()
    override fun onCreate(arguments: Bundle?) { args = arguments ?: Bundle(); super.onCreate(arguments); start() }
    override fun onStart() {
        val result = Bundle(); var status = Activity.RESULT_OK
        var source: File? = null; var track: MusicTrack? = null
        try {
            check(args.getString("emulatorOnly") == "true" && Build.HARDWARE in listOf("ranchu", "goldfish")) { "Emulator only" }
            val inputFile = File(targetContext.cacheDir, "music-test.mp3"); source = inputFile
            context.assets.open("music-tone.mp3").use { input -> inputFile.outputStream().use { input.copyTo(it) } }
            val library = MusicLibrary(targetContext)
            val imported = library.importMp3(Uri.fromFile(inputFile)); track = imported
            check(imported.title == "Conversion check" && imported.artist == "Fit3 test")
            check(library.list().any { it.id == imported.id })
            val b = imported.file.readBytes()
            check(String(b, 0, 4, Charsets.US_ASCII) == "F3SB" && (b[5].toInt() and 255) == 0xbd && b[6].toInt() == 35)
            val frames = (b[8].toInt() and 255) or ((b[9].toInt() and 255) shl 8) or ((b[10].toInt() and 255) shl 16) or ((b[11].toInt() and 255) shl 24)
            check(frames > 0 && b.size == 80 + 83 * frames)
            repeat(frames) { i -> val j = 80 + i * 83; check((b[j].toInt() and 255) == 0x9c && (b[j + 1].toInt() and 255) == 0xbd && b[j + 2].toInt() == 35) }
            result.putString("result", "MP3 decoded and converted to $frames valid SBC frames")
        } catch (e: Throwable) { status = Activity.RESULT_CANCELED; result.putString("error", e.stackTraceToString()) }
        finally { track?.let { MusicLibrary(targetContext).remove(it) }; source?.delete() }
        finish(status, result)
    }
}
