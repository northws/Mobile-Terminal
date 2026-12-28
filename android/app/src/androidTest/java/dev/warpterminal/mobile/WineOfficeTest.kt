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
class WineOfficeTest {
    @Test fun officeRunner() = runBlocking {
        assumeTrue(InstrumentationRegistry.getArguments().getString("wineOffice") == "true")
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val activity = instrumentation.startActivitySync(Intent(context, WineTestActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        val base = Files.createTempDirectory(context.filesDir.toPath(), "test-office-").toFile()
        val wine = WineRuntime(context, base)
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
        var next = 0
        val sessions = GraphicsSessions(context, LinuxEnvironment(context), scope, { ++next }, {}, {})
        sessions.wineOwner = wine::windowOwner
        try {
            wine.installArchive({ File(context.filesDir, "wine-test.zip").inputStream() }) { _, _ -> }
            val normal = wine.container(1)
            val source = File(context.filesDir, "mt-wo.zst")
            assertTrue(runCatching { wine.installOffice({ byteArrayOf(1).inputStream() }) {} }.isFailure)
            assertFalse(wine.office.installed())
            assertTrue(runCatching { wine.installOffice({ source.inputStream() }) { throw CancellationException() } }.exceptionOrNull() is CancellationException)
            wine.installOffice({ source.inputStream() }) {}
            assertTrue(wine.office.installed())
            assertTrue(runCatching { wine.container(1, true) }.isFailure)
            val container = wine.container(2, true)
            assertTrue(wine.office.owns(container))
            for (name in listOf("crypt32.dll", "wintrust.dll", "d2d1.dll", "wined3d.dll", "user32.dll", "kernelbase.dll")) {
                val module = File(wine.office.runner, "lib/wine/x86_64-windows/$name")
                val packaged = File(base, "tools/runners/OFFICE/$name")
                val prefix = File(container, "home/.wine/drive_c/windows/system32/$name")
                assertTrue(name, packaged.length() > 0 && packaged.readBytes().contentEquals(module.readBytes()))
                assertTrue(name, module.readBytes().contentEquals(prefix.readBytes()))
            }
            assertFalse(wine.office.owns(normal))
            val selection = OfficeSelection("D:\\Downloads\\setup.exe", "D:\\Downloads", "16.0.17932.20884", "zh-cn", OfficeEdition.PRO_2024)
            for (id in listOf(1, 2)) {
                val failure = runCatching { wine.deployOffice(id, selection) {} }.exceptionOrNull()
                assertTrue(failure is IllegalStateException)
                assertFalse(wine.hasOfficeClient(id))
            }
            val drive = File(container, "home/.wine/drive_c")
            assertFalse(drive.listFiles()!!.any { it.name.startsWith("mt-office-") })
            withContext(Dispatchers.Main) { sessions.prepare(); sessions.activate() }
            wine.configure(container, WineProfile(sound = false))
            try {
                val report = File(base, "ver.txt")
                val version = wine.run(container, listOf("--version"), diagnostic = report)
                assertTrue(version.waitFor(30, TimeUnit.SECONDS))
                assertTrue(report.readText().contains("11.14"))
                val cmd = wine.run(container, listOf("cmd", "/c", "ver"), diagnostic = report)
                val startup = scope.launch { wine.recoverWineStartup(2, WineBootstrap.OFFICE) { cmd.isAlive } }
                try { assertTrue(cmd.waitFor(45, TimeUnit.SECONDS)) } finally { startup.cancel() }
                assertEquals(0, cmd.exitValue())
                assertTrue(report.readText().contains("Microsoft Windows"))
                File(context.filesDir, "mt-test.exe").copyTo(File(drive, "mt-test.exe"))
                val probe = wine.run(container, listOf("C:\\mt-test.exe"), diagnostic = report)
                assertTrue("Office graphics and WinRT probe timed out", probe.waitFor(45, TimeUnit.SECONDS))
                assertEquals("Office graphics and WinRT probe", 0, probe.exitValue())
                assertTrue(report.readText().contains("Office graphics and WinRT OK"))
                assertArrayEquals(byteArrayOf(2, 0, 0, 0), File(wine.home, "original.docx").readBytes())
                assertFalse(File(wine.home, "pending.tmp").exists())
                val mono = wine.run(container, listOf("Z:\\usr\\share\\wine\\mono\\wine-mono-10.1.0\\lib\\mono\\4.5\\mcs.exe", "--version"), diagnostic = report)
                assertTrue(mono.waitFor(60, TimeUnit.SECONDS))
                assertEquals(0, mono.exitValue())
                assertTrue(report.readText().contains("Mono C# compiler"))
                for (exe in listOf("notepad.exe", "winecfg.exe", "taskmgr.exe")) {
                    android.util.Log.i("WineTest", "Launching $exe")
                    val process = wine.launch(container, listOf("C:\\windows\\system32\\$exe"))
                    withContext(Dispatchers.Main) {
                        val recovery = launch {
                            wine.recoverWineStartup(2, WineBootstrap.OFFICE) {
                                process.isAlive && sessions.tabs.none { it.wineContainer == 2 && it.error == null }
                            }
                        }
                        val tab = withTimeoutOrNull(45000) {
                            while (sessions.tabs.none { it.wineContainer == 2 && !it.pending && it.error == null }) {
                                if (!process.isAlive) check(process.exitValue() == 0) { "$exe exited ${process.exitValue()}" }
                                delay(150)
                            }
                            sessions.tabs.first { it.wineContainer == 2 && !it.pending && it.error == null }
                        } ?: error("Timed out waiting for $exe in the Office container")
                        recovery.cancel()
                        android.util.Log.i("WineTest", "$exe pid=${tab.processId}")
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
