package dev.warpterminal.mobile

import android.content.Intent
import android.graphics.Bitmap
import android.graphics.Color
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.InputDevice
import android.view.MotionEvent
import android.view.PixelCopy
import android.widget.FrameLayout
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.nio.file.Files
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.*
import kotlin.math.abs
import kotlin.math.roundToInt
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class WineResizeTest {
    @Test fun resizeWindow() = runBlocking {
        val args = InstrumentationRegistry.getArguments()
        assumeTrue(args.getString("wineResize") == "true")
        val native = args.getString("nativeWine") == "true"
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val activity = instrumentation.startActivitySync(Intent(context, WineTestActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        val base = Files.createTempDirectory(context.filesDir.toPath(), "wr").toFile()
        val wine = WineRuntime(context, base)
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
        var next = 0
        val sessions = GraphicsSessions(context, LinuxEnvironment(context), scope, { ++next }, {}, {})
        sessions.wineOwner = wine::windowOwner
        try {
            wine.installArchive({ File(context.filesDir, "wine-test.zip").inputStream() }) { _, _ -> }
            withContext(Dispatchers.Main) { sessions.prepare(!native); sessions.activate() }
            val first = wine.container(1)
            val profile = WineProfile(if (native) WineDisplay.WAYLAND else WineDisplay.X11, sound = false)
            wine.configure(first, profile)
            File(context.filesDir, "mt-test.exe").copyTo(File(first, "home/.wine/drive_c/mt-test.exe"))
            try {
                val desktop = wine.launch(first, emptyList())
                delay(2400)
                check(desktop.isAlive)
                val log = File(base, "size.log")
                val app = wine.run(first, listOf("C:\\mt-test.exe", "resize"), diagnostic = log)
                withContext(Dispatchers.Main) {
                    withTimeout(25000) { while (sessions.tabs.isEmpty() && app.isAlive) delay(80) }
                    val tab = sessions.tabs.single()
                    val root = FrameLayout(activity)
                    activity.setContentView(root)
                    val pid = tab.processId
                    assertTrue(pid > 0)
                    fun attach(detached: Boolean, scale: WineScale) = GraphicsView(activity, tab.windowId, detached).apply {
                        clipboardSync = false
                        wineScale = scale
                        root.addView(this, FrameLayout.LayoutParams(1000, 730))
                        requestFocus()
                    }
                    var view = attach(true, profile.scale)
                    suspend fun records(prefix: String) = withContext(Dispatchers.IO) {
                        log.readLines().filter { it.startsWith(prefix) }
                    }
                    suspend fun verify(w: Int, h: Int) {
                        view.layoutParams = FrameLayout.LayoutParams(w, h)
                        val factor = view.wineScale.factor.takeIf { it > 0f } ?: context.resources.displayMetrics.density
                        val width = (w / factor).roundToInt()
                        val height = (h / factor).roundToInt()
                        val matched = withTimeoutOrNull(6000) {
                            while (app.isAlive) {
                                delay(80)
                                val size = records("size ").lastOrNull()?.trim()?.split(' ')?.drop(1)?.mapNotNull { it.toIntOrNull() }
                                if (size?.size != 4 || abs(size[0] - width) > 1 || abs(size[1] - height) > 1) continue
                                if (size[2] !in width - 40..width || size[3] !in height - 80..height) continue
                                if (view.width == w && view.height == h && view.holder.surface.isValid && painted(view)) {
                                    return@withTimeoutOrNull true
                                }
                            }
                            false
                        }
                        if (matched != true) fail("Expected ${width}x$height and repainted client, " +
                            "got ${records("size ").takeLast(3)} ${records("screen ").lastOrNull()}")
                        assertSame(tab, sessions.tabs.single())
                        assertEquals(pid, tab.processId)
                    }
                    verify(1000, 730)
                    verify(1500, 940)
                    verify(810, 1030)
                    view.wineScale = WineScale.P100
                    verify(810, 1030)
                    view.wineScale = WineScale.P150
                    verify(810, 1030)
                    for (i in 1..8) {
                        view.layoutParams = FrameLayout.LayoutParams(810 + 35 * i, 1030 - 40 * i)
                        delay(18)
                    }
                    verify(1120, 690)
                    val time = SystemClock.uptimeMillis()
                    for (action in listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP)) {
                        val event = MotionEvent.obtain(time, SystemClock.uptimeMillis(), action, view.width * .88f, view.height * .88f, 0)
                        event.source = InputDevice.SOURCE_MOUSE
                        try { assertTrue(view.onTouchEvent(event)) } finally { event.recycle() }
                        delay(90)
                    }
                    val hit = withTimeoutOrNull(3000) {
                        while (records("click ").isEmpty()) delay(60)
                        records("click ").last().trim()
                    }
                    assertEquals("click 1", hit)
                    root.removeView(view)
                    view = attach(false, WineScale.P125)
                    verify(1080, 750)
                    view.wineScale = WineScale.SYSTEM
                    verify(1080, 750)
                    sessions.close(tab)
                    withTimeout(10000) { while (tab in sessions.tabs) delay(100) }
                }
            } finally { wine.run(first, listOf("-k"), true).waitFor(10, TimeUnit.SECONDS) }
        } finally {
            withContext(Dispatchers.Main) { sessions.dispose(); scope.cancel(); activity.finish() }
            Files.walk(base.toPath()).use { it.sorted(Comparator.reverseOrder()).forEach(Files::delete) }
        }
    }

    private suspend fun painted(view: GraphicsView): Boolean {
        val frame = Bitmap.createBitmap(100, 100, Bitmap.Config.ARGB_8888)
        val done = CompletableDeferred<Int>()
        PixelCopy.request(view, frame, { done.complete(it) }, Handler(Looper.getMainLooper()))
        val valid = done.await() == PixelCopy.SUCCESS && frame.getPixel(50, 50) == Color.WHITE &&
            frame.getPixel(88, 50) == Color.WHITE && frame.getPixel(50, 88) == Color.WHITE &&
            frame.getPixel(88, 88) == Color.BLACK
        frame.recycle()
        return valid
    }
}
