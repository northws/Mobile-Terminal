package dev.warpterminal.mobile

import android.content.Intent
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

@RunWith(AndroidJUnit4::class)
class WineRunnerTest {
    @Test fun switchAndRestore(): Unit = runBlocking {
        val args = InstrumentationRegistry.getArguments()
        assumeTrue(args.getString("wineRunner") == "true")
        val inst = InstrumentationRegistry.getInstrumentation()
        val context = inst.targetContext
        val activity = inst.startActivitySync(Intent(context, WineTestActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        val base = Files.createTempDirectory(context.filesDir.toPath(), "test-runner-").toFile()
        val wine = WineRuntime(context, base)
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
        var next = 0
        val sessions = GraphicsSessions(context, LinuxEnvironment(context), scope, { ++next }, {}, {})
        sessions.wineOwner = wine::windowOwner
        try {
            wine.installArchive({ File(context.filesDir, "wine-test.zip").inputStream() }) { _, _ -> }
            val version = when (args.getString("wineVariant")) {
                "ge" -> WineRunner.GE_1120
                "cachy" -> WineRunner.CACHY_1204
                else -> WineRunner.WINE_1123
            }
            val archive = File(context.filesDir, "mt-runner.tar.xz")
            val bad = runCatching { wine.installRunner(version, { byteArrayOf(1).inputStream() }) {} }
            assertTrue(bad.exceptionOrNull() is IllegalArgumentException)
            val aborted = runCatching { wine.installRunner(version, { archive.inputStream() }) { throw CancellationException() } }
            assertTrue(aborted.exceptionOrNull() is CancellationException)
            assertFalse(wine.runners.installed(version))
            assertFalse(File(base, "runners/.install").exists())
            wine.installRunner(version, { archive.inputStream() }) {}
            assertTrue(wine.runners.installed(version))
            assertTrue(wine.runners.wayland(version))
            val state = WineState(WineProfile(), emptyList())
            wine.switchRunner(1, version, state)
            val container = wine.container(1)
            assertEquals(version, wine.runnerFor(1))
            assertTrue(wine.snapshots.list(1).isEmpty())
            val drive = File(container, "home/.wine/drive_c")
            val sentinel = File(drive, "keep.txt").apply { writeText("keep") }
            // Reimport the packaged binaries as updates. A bad digest must not publish a version.
            wine.configure(container, WineProfile(sound = false))
            val builds = mutableMapOf<WineDriver, String>()
            for (type in WineDriver.entries) {
                val dir = if (type == WineDriver.GL) "office" else "turnip-26.3.3"
                val file = File(base, "tools/$dir/${type.library}")
                assertTrue(runCatching { wine.drivers.install(type, "0".repeat(64)) { file.inputStream() } }.isFailure)
                assertTrue(wine.drivers.list(type).isEmpty())
                val hash = java.security.MessageDigest.getInstance("SHA-256").digest(file.readBytes())
                    .joinToString("") { "%02x".format(it) }
                val build = wine.drivers.install(type, hash) { file.inputStream() }
                assertEquals(build, wine.drivers.list(type).single())
                assertEquals(if (type == WineDriver.GL) "22.3.6" else "26.3.3", build.version)
                builds[type] = build.key
            }
            withContext(Dispatchers.Main) { sessions.prepare(); sessions.activate() }
            val displays = if (version.customProton) listOf(WineDisplay.WAYLAND, WineDisplay.X11, WineDisplay.WAYLAND)
                else WineDisplay.entries
            for (display in displays) {
                wine.configure(container, WineProfile(display = display, sound = false,
                    gl = if (display == WineDisplay.X11) WineGl.SOFTPIPE else WineGl.DEFAULT,
                    glBuild = builds.getValue(WineDriver.GL), turnipBuild = builds.getValue(WineDriver.TURNIP),
                    vulkan = args.getString("wineRunnerVulkan") == "true"))
                try {
                    val process = wine.launch(container, listOf("C:\\windows\\system32\\notepad.exe"))
                    withContext(Dispatchers.Main) {
                        val recovery = if (version.customProton) launch {
                            wine.recoverWineStartup(1, WineBootstrap.PROTON) { process.isAlive && sessions.tabs.none { it.wineContainer == 1 } }
                        } else null
                        val tab = withTimeout(45000) {
                            while (sessions.tabs.none { it.wineContainer == 1 && !it.pending && it.error == null }) {
                                if (!process.isAlive) check(process.exitValue() == 0) { "Notepad exited ${process.exitValue()}" }
                                delay(150)
                            }
                            sessions.tabs.first { it.wineContainer == 1 && !it.pending && it.error == null }
                        }
                        recovery?.cancel()
                        val view = GraphicsView(activity, tab.windowId, false)
                        activity.setContentView(view)
                        verifyWineWindow(view)
                        withContext(Dispatchers.IO) {
                            assertTrue(runCatching { wine.switchRunner(1, WineRunner.WINLATOR, state) }.isFailure)
                        }
                        sessions.close(tab)
                        withTimeout(15000) { while (tab in sessions.tabs) delay(100) }
                    }
                } finally {
                    assertTrue(wine.run(container, listOf("-k"), true).waitFor(15, TimeUnit.SECONDS))
                    delay(1000)
                }
            }
            val dll = File(drive, "windows/system32/d3d11.dll").apply { writeText("custom") }
            wine.switchRunner(1, WineRunner.WINLATOR, state)
            assertEquals(WineRunner.WINLATOR, wine.runnerFor(1))
            assertEquals("keep", sentinel.readText())
            assertEquals("custom", dll.readText())
            wine.snapshot(1, SnapshotAction.RESTORE, wine.snapshots.list(1).single().key, state) { assertEquals(state, it) }
            assertEquals(version, wine.runnerFor(1))
            assertEquals("keep", sentinel.readText())
        } finally {
            withContext(Dispatchers.Main) { sessions.dispose(); scope.cancel(); activity.finish() }
            cleanWineTree(base)
        }
    }
}
