package dev.warpterminal.mobile

import android.content.Intent
import android.graphics.Bitmap
import android.os.Handler
import android.os.Looper
import android.view.PixelCopy
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.nio.file.Files
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.*
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

internal suspend fun verifyWineWindow(view: GraphicsView) {
    delay(2000)
    val frame = Bitmap.createBitmap(240, 160, Bitmap.Config.ARGB_8888)
    try {
        val result = CompletableDeferred<Int>()
        PixelCopy.request(view, frame, { result.complete(it) }, Handler(Looper.getMainLooper()))
        assertEquals(PixelCopy.SUCCESS, withTimeout(5000) { result.await() })
        val pixels = IntArray(frame.width * frame.height)
        frame.getPixels(pixels, 0, frame.width, 0, 0, frame.width, frame.height)
        assertTrue("No visible window content", pixels.toSet().size > 3)
    } finally { frame.recycle() }
}

@RunWith(AndroidJUnit4::class)
class WineOptionsTest {
    @Test fun containerOptions() = runBlocking {
        val args = InstrumentationRegistry.getArguments()
        assumeTrue(args.getString("wineOptions") == "true")
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val activity = instrumentation.startActivitySync(Intent(context, WineTestActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        val base = Files.createTempDirectory(context.filesDir.toPath(), "test-options-").toFile()
        val wine = WineRuntime(context, base)
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
        var next = 0
        val sessions = GraphicsSessions(context, LinuxEnvironment(context), scope, { ++next }, {}, {})
        sessions.wineOwner = wine::windowOwner
        val native = args.getString("nativeWine") == "true"
        try {
            wine.installArchive({ File(context.filesDir, "wine-test.zip").inputStream() }) { _, _ -> }
            val container = wine.container(1)
            val profile = WineProfile(if (native) WineDisplay.WAYLAND else WineDisplay.X11, sound = false)
            val state = WineState(profile, listOf("test.exe"))
            val file = File(container, "home/.wine/drive_c/check.txt").apply { writeText("before") }
            val reparse = File(file.parentFile, "office-link").apply { createNewFile() }
            val data = byteArrayOf(12, 0, 0, -96, 1, 0, 0, 0)
            android.system.Os.setxattr(reparse.path, "user.WINEREPARSE", data, 0)
            val shared = File(wine.home, "check.txt").apply { writeText("original") }
            wine.changeAddon(1, WineAddon.LIBERATION, false, null) {}
            wine.snapshot(1, SnapshotAction.CREATE, "测试", state) { fail() }
            val saved = wine.snapshots.list(1).single()
            android.system.Os.removexattr(reparse.path, "user.WINEREPARSE")
            file.writeText("changed")
            shared.writeText("shared")
            wine.changeAddon(1, WineAddon.LIBERATION, true, null) {}
            var restored: WineState? = null
            wine.snapshot(1, SnapshotAction.RESTORE, saved.key, state.copy(profile = WineProfile())) { restored = it }
            assertEquals(state, restored)
            assertEquals("before", file.readText())
            assertTrue(data.contentEquals(android.system.Os.getxattr(reparse.path, "user.WINEREPARSE")))
            android.system.Os.removexattr(reparse.path, "user.WINEREPARSE")
            assertEquals("shared", shared.readText())
            assertTrue(Files.isSameFile(File(container, "home/.wine/dosdevices/d:").toPath(), wine.home.toPath()))
            assertEquals(setOf(WineAddon.LIBERATION), wine.installedAddons(1))
            assertEquals(2, wine.snapshots.list(1).size)
            wine.snapshot(1, SnapshotAction.DELETE, saved.key, state) { fail() }
            assertEquals("恢复前自动备份", wine.snapshots.list(1).single().name)
            withContext(Dispatchers.Main) { sessions.prepare(!native); sessions.activate() }
            wine.configure(container, profile)
            try {
                for (exe in listOf("winecfg.exe", "taskmgr.exe")) {
                    android.util.Log.i("WineTest", "Launching $exe native=$native")
                    val p = wine.launch(container, listOf("C:\\windows\\system32\\$exe"))
                    withContext(Dispatchers.Main) {
                        val tab = withTimeout(45000) {
                            while (sessions.tabs.none { it.wineContainer == 1 && !it.pending && it.error == null }) {
                                if (!p.isAlive) check(p.exitValue() == 0) { "$exe exited ${p.exitValue()}" }
                                delay(100)
                            }
                            sessions.tabs.first { it.wineContainer == 1 }
                        }
                        val view = GraphicsView(activity, tab.windowId, false)
                        activity.setContentView(view)
                        verifyWineWindow(view)
                        sessions.close(tab)
                        withTimeout(20000) { while (tab in sessions.tabs) delay(100) }
                        delay(1200)
                    }
                }
            } finally { wine.run(container, listOf("-k"), true).waitFor(15, TimeUnit.SECONDS) }
        } finally {
            withContext(Dispatchers.Main) { sessions.dispose(); scope.cancel(); activity.finish() }
            cleanWineTree(base)
        }
    }
}
