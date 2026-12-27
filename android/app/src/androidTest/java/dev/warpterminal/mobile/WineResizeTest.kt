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
                        wineWindow = true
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
                    checkScroll(view) { records("wheel ").map { it.trim() } }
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

    private suspend fun checkScroll(view: GraphicsView, records: suspend () -> List<String>) {
        val down = SystemClock.uptimeMillis()
        fun coords(x: Float, y: Float) = MotionEvent.PointerCoords().also { it.x = x; it.y = y; it.pressure = 1f }
        fun send(action: Int, source: Int, vararg points: MotionEvent.PointerCoords) {
            val props = Array(points.size) { index -> MotionEvent.PointerProperties().apply {
                id = index
                toolType = MotionEvent.TOOL_TYPE_FINGER
            } }
            val event = MotionEvent.obtain(down, SystemClock.uptimeMillis(), action, points.size, props,
                points, 0, 0, 1f, 1f, 0, 0, source, 0)
            try {
                assertTrue(if (action == MotionEvent.ACTION_SCROLL) view.dispatchGenericMotionEvent(event)
                    else view.dispatchTouchEvent(event))
            } finally { event.recycle() }
        }
        suspend fun expect(line: String) {
            val ok = withTimeoutOrNull(3000) {
                while (line !in records()) delay(50)
                true
            }
            assertTrue("Missing $line, got ${records()}", ok == true)
        }
        val x = view.width / 2f
        val y = view.height / 2f
        // Android keyboard touchpads can emit a series of fractional mouse axes.
        repeat(4) {
            send(MotionEvent.ACTION_SCROLL, InputDevice.SOURCE_MOUSE, coords(x, y).apply {
                setAxisValue(MotionEvent.AXIS_VSCROLL, -.25f)
            })
        }
        expect("wheel v -120")
        send(MotionEvent.ACTION_SCROLL, InputDevice.SOURCE_TOUCHPAD, coords(x, y).apply {
            setAxisValue(MotionEvent.AXIS_HSCROLL, 1f)
        })
        expect("wheel h 120")
        if (android.os.Build.VERSION.SDK_INT >= 34) {
            val before = records().size
            for (action in listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE, MotionEvent.ACTION_UP)) {
                val event = checkNotNull(MotionEvent.obtain(down, SystemClock.uptimeMillis(), action, 1,
                    arrayOf(MotionEvent.PointerProperties().apply { id = 0; toolType = MotionEvent.TOOL_TYPE_FINGER }),
                    arrayOf(coords(x, y).apply {
                        if (action == MotionEvent.ACTION_MOVE) setAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_Y_DISTANCE, 15f * view.resources.displayMetrics.density)
                    }), 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_MOUSE, view.display.displayId,
                    0, MotionEvent.CLASSIFICATION_TWO_FINGER_SWIPE))
                assertTrue(event.isTouchpadScroll())
                assertTrue(view.onGenericMotionEvent(event))
                event.recycle()
            }
            withTimeout(3000) { while ("wheel v -120" !in records().drop(before)) delay(50) }
        }
        for (relative in listOf(false, true)) {
            view.touchpad = relative
            val before = records().size
            val screen = InputDevice.SOURCE_TOUCHSCREEN
            val offset = 36f * view.resources.displayMetrics.density
            send(MotionEvent.ACTION_DOWN, screen, coords(x, y))
            send(MotionEvent.ACTION_POINTER_DOWN or (1 shl 8), screen, coords(x, y), coords(x + 80, y))
            send(MotionEvent.ACTION_MOVE, screen, coords(x, y + offset), coords(x + 80, y + offset))
            send(MotionEvent.ACTION_POINTER_UP or (1 shl 8), screen, coords(x, y + offset), coords(x + 80, y + offset))
            send(MotionEvent.ACTION_UP, screen, coords(x, y + offset))
            // Wine may coalesce the two detents into one WM_MOUSEWHEEL of +240.
            val received = withTimeoutOrNull(3000) {
                while (records().drop(before).filter { it.startsWith("wheel v ") }
                        .sumOf { it.substringAfterLast(' ').toInt() } != 240) delay(50)
                true
            }
            assertTrue("Two fingers, touchpad=$relative, before=$before, received ${records()}", received == true)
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
