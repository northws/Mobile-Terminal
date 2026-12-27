package dev.warpterminal.mobile

import android.graphics.Bitmap
import android.os.Handler
import android.os.Looper
import android.view.KeyEvent
import android.view.PixelCopy
import kotlinx.coroutines.CompletableDeferred
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.nio.file.Files
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class WineSessionTest {
    @Test fun standaloneWine() = runBlocking {
        assumeTrue(InstrumentationRegistry.getArguments().getString("wine") == "true")
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val activity = InstrumentationRegistry.getInstrumentation().startActivitySync(
            android.content.Intent(context, WineTestActivity::class.java).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK))
        val input = File(context.filesDir, "wine-test.zip")
        val base = Files.createTempDirectory(context.filesDir.toPath(), "test-wine-").toFile()
        val wine = WineRuntime(context, base)
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
        var next = 0
        val sessions = GraphicsSessions(context, LinuxEnvironment(context), scope, { ++next }, {}, {})
        sessions.wineOwner = wine::windowOwner
        try {
            wine.installArchive(if (input.isFile) ({ input.inputStream() }) else null) { _, _ -> }
            assertTrue(wine.installed())
            withContext(Dispatchers.Main) { sessions.prepare(); sessions.activate() }
            val first = wine.container(1)
            val report = File(base, "check.txt")
            val cmd = wine.run(first, listOf("cmd", "/c", "ver"), diagnostic = report)
            assertTrue(cmd.waitFor(40, TimeUnit.SECONDS))
            val output = report.readText()
            assertEquals(0, cmd.exitValue())
            assertTrue(output.contains("Microsoft Windows"))
            val second = wine.container(2)
            lateinit var active: GraphicsView
            suspend fun open(container: File, vararg app: String): GraphicsTab {
                val before = withContext(Dispatchers.Main) { sessions.tabs.toList() }
                val process = wine.launch(container, app.toList())
                return withContext(Dispatchers.Main) {
                    withTimeout(40000) {
                        while (sessions.tabs.none { it !in before }) {
                            if (!process.isAlive) check(process.exitValue() == 0) { "App exit code " + process.exitValue() }
                            delay(100)
                        }
                        val window = sessions.tabs.first { it !in before }
                        val view = GraphicsView(activity, window.windowId, false).apply { clipboardSync = false }
                        activity.setContentView(view)
                        view.requestFocus()
                        active = view
                        delay(2200)
                        val frame = Bitmap.createBitmap(240, 160, Bitmap.Config.ARGB_8888)
                        val result = CompletableDeferred<Int>()
                        PixelCopy.request(view, frame, { result.complete(it) }, Handler(Looper.getMainLooper()))
                        assertEquals(PixelCopy.SUCCESS, result.await())
                        val pixels = IntArray(frame.width * frame.height)
                        frame.getPixels(pixels, 0, frame.width, 0, 0, frame.width, frame.height)
                        frame.recycle()
                        val colors = pixels.toSet().size
                        android.util.Log.i("WineTest", "colors=$colors")
                        assertTrue("No visible window content", colors > 3)
                        android.util.Log.i("WineTest", "pid=" + window.processId + " container=" + window.wineContainer +
                            " windows=" + sessions.tabs.size)
                        assertEquals(container.name.toInt(), window.wineContainer)
                        window
                    }
                }
            }
            suspend fun close(window: GraphicsTab) = withContext(Dispatchers.Main) {
                sessions.close(window)
                withTimeout(12000) { while (window in sessions.tabs) delay(100) }
            }
            val notepad = """C:\windows\system32\notepad.exe"""
            try {
                val a = open(first, notepad)
                val b = open(second, notepad)
                val saved = File(wine.home, "Downloads/sample file.txt").apply { parentFile!!.mkdirs(); writeText("ready") }
                val reportDrive = File(base, "drive.txt")
                val dir = wine.run(first, listOf("cmd", "/c", "dir", "D:\\Downloads\\*"), diagnostic = reportDrive)
                assertTrue(dir.waitFor(12, TimeUnit.SECONDS))
                assertTrue("D: drive could not read the test file", reportDrive.readText().contains("sample file.txt"))
                val c = open(first, notepad, """D:\Downloads\sample file.txt""")
                assertTrue("No open file in notepad", c.title.contains("sample file", ignoreCase = true))
                delay(1400)
                assertEquals(3, sessions.tabs.size)
                assertEquals(0, sessions.linuxCount)
                suspend fun keys(vararg keys: Int) = withContext(Dispatchers.Main) {
                    for (key in keys) {
                        val action = if (key > 0) KeyEvent.ACTION_DOWN else KeyEvent.ACTION_UP
                        assertTrue(active.dispatchKeyEvent(KeyEvent(action, kotlin.math.abs(key))))
                        delay(70)
                    }
                }
                keys(KeyEvent.KEYCODE_A, -KeyEvent.KEYCODE_A)
                withContext(Dispatchers.Main) { sessions.close(c) }
                delay(900)
                assertEquals(listOf(a, b, c), sessions.tabs.toList())
                keys(KeyEvent.KEYCODE_ESCAPE, -KeyEvent.KEYCODE_ESCAPE)
                delay(450)
                assertEquals("ready", saved.readText())
                keys(KeyEvent.KEYCODE_CTRL_LEFT, KeyEvent.KEYCODE_S, -KeyEvent.KEYCODE_S, -KeyEvent.KEYCODE_CTRL_LEFT)
                withTimeout(6000) { while (saved.readText().trim() != "aready") delay(100) }
                close(c)
                close(b)
                assertEquals(listOf(a), sessions.tabs.toList())
                close(a)
                val z = open(second, """C:\7-Zip\7zFM.exe""")
                close(z)
                val imported = FileExchange(context.contentResolver, wine.home).importStream("sample app.exe") {
                    File(first, "home/.wine/drive_c/windows/system32/notepad.exe").inputStream()
                }
                assertEquals("~/Downloads/sample app.exe", imported)
                val external = open(second, """D:\Downloads\sample app.exe""")
                close(external)
                val manager = open(first, """C:\windows\system32\winefile.exe""", """C:\""")
                close(manager)
            } finally {
                for (container in listOf(first, second)) wine.run(container, listOf("-k"), true).waitFor(10, TimeUnit.SECONDS)
            }
        } finally {
            withContext(Dispatchers.Main) { sessions.dispose(); scope.cancel(); activity.finish() }
            Files.walk(base.toPath()).use { it.sorted(Comparator.reverseOrder()).forEach(Files::delete) }
        }
    }
}
