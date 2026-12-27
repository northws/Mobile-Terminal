package dev.warpterminal.mobile

import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import java.nio.file.Files
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.*
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class WineDeviceTest {
    @Test fun components() = runBlocking {
        val args = InstrumentationRegistry.getArguments()
        assumeTrue(args.getString("wineGpu") == "true")
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val activity = InstrumentationRegistry.getInstrumentation().startActivitySync(
            android.content.Intent(context, WineTestActivity::class.java).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK))
        val base = Files.createTempDirectory(context.filesDir.toPath(), "wg").toFile()
        val wine = WineRuntime(context, base)
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
        var next = 0
        val sessions = GraphicsSessions(context, LinuxEnvironment(context), scope, { ++next }, {}, {})
        val failures = mutableListOf<String>()
        val native = args.getString("nativeWine") == "true"
        try {
            wine.installArchive({ File(context.filesDir, "wine-test.zip").inputStream() }) { _, _ -> }
            // Incomplete GPU archives must leave the installed runtime usable.
            val bad = runCatching { wine.installGpuArchive({ byteArrayOf(1, 2, 3).inputStream() }) {} }
            assertTrue(bad.exceptionOrNull() is IllegalArgumentException)
            assertFalse(wine.gpuInstalled())
            assertTrue(wine.installed())
            wine.installGpuArchive({ File(context.filesDir, "wine-gpu-test.zip").inputStream() }) {}
            assertTrue(wine.gpuInstalled())
            withContext(Dispatchers.Main) { sessions.prepare(!native); sessions.activate() }
            val updated = args.getString("wineGpu11") == "true"
            val first = if (updated) {
                wine.installRunner(WineRunner.WINE_1123, { File(context.filesDir, "mt-runner.tar.xz").inputStream() }) {}
                wine.container(1, initial = WineRunner.WINE_1123)
            } else wine.container(1)
            val profile = WineProfile(if (native) WineDisplay.WAYLAND else WineDisplay.X11,
                WineRenderer.VKD3D, sound = true, gamepad = true,
                preset = args.getString("winePreset")?.let(WineBoxPreset::valueOf) ?: WineBoxPreset.INTERMEDIATE,
                turnip = if (updated) WineTurnip.V2633 else WineTurnip.V2632,
                gl = if (updated && !native) WineGl.ZINK else WineGl.DEFAULT,
                frameLimit = WineFrameLimit.FPS60,
                memory = WineMemory.M512, hud = WineHud.FPS)
            val drive = File(first, "home/.wine/drive_c")
            val originals = listOf("system32", "syswow64").flatMap { arch ->
                profile.dlls.map { File(drive, "windows/$arch/$it.dll") }
            }.associateWith { it.readBytes() }
            wine.configure(first, profile)
            File(context.filesDir, "mt-test.exe").copyTo(File(drive, "mt-test.exe"))
            val pad = WinePad(first)
            val stick = MotionEvent.obtain(0, 1, MotionEvent.ACTION_MOVE, .5f, 0f, 0)
            stick.source = InputDevice.SOURCE_JOYSTICK
            assertTrue(pad.motion(stick))
            pad.key(KeyEvent(0, 2, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_BUTTON_A, 0, 0,
                stick.deviceId, 0, 0, InputDevice.SOURCE_GAMEPAD))
            stick.recycle()
            WineAudio(first).use { audio ->
                try {
                    // Keep Explorer alive as in WineSessions, including between console probes.
                    val desktop = wine.launch(first, emptyList())
                    delay(2400)
                    check(desktop.isAlive) { "Explorer exited with ${desktop.exitValue()}" }
                    val modes = listOf("pad", "audio", "gpu11", "gpu12") +
                        if (updated && !native) listOf("gl") else emptyList()
                    for (mode in modes) {
                        val p = wine.run(first, listOf("C:\\mt-test.exe", mode))
                        if (!p.waitFor(45, TimeUnit.SECONDS)) { failures.add("$mode timed out"); p.destroyForcibly(); continue }
                        if (p.exitValue() != 0) failures.add("$mode code=${p.exitValue()}")
                        android.util.Log.i("WineTest", "$mode code=${p.exitValue()} audio=${audio.bytesWritten.get()}")
                    }
                    if (audio.bytesWritten.get() == 0L) failures.add("no AudioTrack bytes")
                    val present = wine.run(first, listOf("C:\\mt-test.exe", "present"))
                    val refreshed = withContext(Dispatchers.Main) {
                        withTimeoutOrNull(18000) {
                            while (sessions.tabs.isEmpty() && present.isAlive) delay(100)
                            val tab = sessions.tabs.firstOrNull() ?: return@withTimeoutOrNull false
                            val view = GraphicsView(activity, tab.windowId, false).apply { clipboardSync = false }
                            activity.setContentView(view)
                            val frame = android.graphics.Bitmap.createBitmap(160, 120, android.graphics.Bitmap.Config.ARGB_8888)
                            var green = false
                            var blue = false
                            while (present.isAlive && !blue) {
                                delay(150)
                                if (!view.holder.surface.isValid) continue
                                val done = CompletableDeferred<Int>()
                                android.view.PixelCopy.request(view, frame, { done.complete(it) },
                                    android.os.Handler(android.os.Looper.getMainLooper()))
                                if (done.await() != android.view.PixelCopy.SUCCESS) continue
                                val pixels = IntArray(160 * 120)
                                frame.getPixels(pixels, 0, 160, 0, 0, 160, 120)
                                val color = if (green) android.graphics.Color.BLUE else android.graphics.Color.GREEN
                                if (pixels.count { it == color } > 300) {
                                    if (green) blue = true else green = true
                                }
                            }
                            frame.recycle()
                            blue
                        }
                    }
                    if (!present.waitFor(30, TimeUnit.SECONDS)) { present.destroyForcibly(); failures.add("present hung") }
                    else if (present.exitValue() != 0) failures.add("present code=${present.exitValue()}")
                    if (refreshed != true) failures.add("did not see green followed by blue")
                } finally { wine.run(first, listOf("-k"), true).waitFor(10, TimeUnit.SECONDS) }
            }
            wine.configure(first, WineProfile())
            originals.forEach { (dll, bytes) -> assertArrayEquals(dll.name, bytes, dll.readBytes()) }
            val custom = File(drive, "windows/system32/d3d11.dll")
            custom.writeText("test-custom")
            wine.configure(first, profile.copy(renderer = WineRenderer.DXVK))
            wine.configure(first, WineProfile())
            assertEquals("test-custom", custom.readText())
            assertTrue(failures.toString(), failures.isEmpty())
        } finally {
            withContext(Dispatchers.Main) { sessions.dispose(); scope.cancel(); activity.finish() }
            Files.walk(base.toPath()).use { it.sorted(Comparator.reverseOrder()).forEach(Files::delete) }
        }
    }
}
