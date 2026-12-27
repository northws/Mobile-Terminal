package dev.warpterminal.mobile

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.IBinder
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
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
class WineSwitchTest {
    // Explicit first-run smoke test for a fresh preview package. Leave it ready to use.
    @Test fun installAndSwitch() = runBlocking {
        assumeTrue(InstrumentationRegistry.getArguments().getString("winePreview") == "true")
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        require(context.packageName.endsWith(".beta.preview"))
        val bootUml = InstrumentationRegistry.getArguments().getString("wineUml") == "true"
        val archive = File(context.filesDir, "wine-test.zip")
        val preview = File(context.filesDir, "wine")
        val marker = File(preview, ".preview-test")
        require(archive.isFile && (!preview.exists() || marker.isFile))
        val connected = CompletableDeferred<TerminalService>()
        val connection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName, binder: IBinder) {
                connected.complete((binder as TerminalService.LocalBinder).service)
            }
            override fun onServiceDisconnected(name: ComponentName) = Unit
        }
        val activity = instrumentation.startActivitySync(Intent(context, WineTestActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        val intent = Intent(context, TerminalService::class.java)
        check(context.bindService(intent, connection, Context.BIND_AUTO_CREATE))
        try {
            val service = withTimeout(10000) { connected.await() }
            service.awaitInitialCheck()
            check(service.backendChoice == null || service.backendChoice == LinuxBackendChoice.WINE)
            if (!preview.exists()) {
                check(preview.mkdirs() && marker.createNewFile())
            }
            service.wine.installArchive({ archive.inputStream() }) { _, _ -> }
            withContext(Dispatchers.Main) {
                service.chooseBackend(LinuxBackendChoice.WINE, service.uml.resources)
                assertEquals(Installation.Ready, service.installation)
                if (service.wineSessions.pendingRunner(1)) {
                    assertEquals(WineRunner.WINE_1123, service.wineSessions.runner(1))
                    service.wineSessions.changeRunner(1, WineRunner.WINLATOR, null)
                    withTimeout(45000) { while (service.wineSessions.runnerTask != null) delay(100) }
                    assertEquals(WineRunner.WINLATOR, service.wineSessions.runner(1))
                }
                context.startForegroundService(intent.setAction(TerminalService.WINE_APP))
                val sessions = service.graphics
                withTimeout(45000) { while (sessions.tabs.isEmpty()) delay(100) }
                val tab = sessions.tabs.single()
                fun attach() {
                    service.selectTab(tab.id)
                    activity.setContentView(GraphicsView(activity, tab.windowId, false).apply { clipboardSync = false })
                }
                attach()
                delay(1200)
                assertEquals(1, tab.wineContainer)
                val pid = tab.processId
                assertTrue(service.labels().single().second.startsWith("容器 1"))
                for (target in listOf(LinuxBackendChoice.TAWCROOT, LinuxBackendChoice.UML)) {
                    if (target == LinuxBackendChoice.UML && !umlSupported()) continue
                    service.switchBackend(target)
                    assertEquals(target, service.backendChoice)
                    activity.setContentView(android.widget.TextView(activity).apply { text = target.label })
                    delay(800)
                    assertTrue(service.labels().isEmpty())
                    assertEquals(1, service.wine.windowOwner(pid))
                    assertEquals(tab, sessions.tabs.single())
                    if (bootUml && target == LinuxBackendChoice.UML) {
                        val disk = File(context.filesDir, "uml")
                        val testDisk = File(disk, ".wine-switch-test")
                        require(testDisk.isFile || (!disk.exists() && disk.mkdirs() && testDisk.createNewFile()))
                        if (!service.uml.installed()) {
                            context.startForegroundService(intent.setAction(TerminalService.INSTALL))
                            withTimeout(240000) {
                                while (service.installation != Installation.Ready) {
                                    check(service.installation !is Installation.Failed) { service.installation.toString() }
                                    delay(250)
                                }
                            }
                        }
                        checkNotNull(service.addTab())
                        val console = service.tabs.single()
                        withTimeout(90000) { while (!console.ready || !service.uml.hasSessionTools()) delay(200) }
                        assertEquals(1, service.wine.windowOwner(pid))
                        service.switchBackend(LinuxBackendChoice.WINE)
                        assertEquals(LinuxBackendChoice.UML, service.backendChoice)
                        service.closeAndSwitch(LinuxBackendChoice.WINE)
                        withTimeout(140000) { while (service.pendingBackend != null) delay(200) }
                        assertTrue(!service.uml.running() && console.exited)
                    } else service.switchBackend(LinuxBackendChoice.WINE)
                    assertEquals(LinuxBackendChoice.WINE, service.backendChoice)
                    assertEquals(Installation.Ready, service.installation)
                    assertEquals(tab.id, service.labels().single().first)
                    attach()
                    delay(700)
                    assertEquals(pid, tab.processId)
                }
                sessions.close(tab)
                withTimeout(12000) { while (sessions.tabs.isNotEmpty()) delay(100) }
                service.wineSessions.shutdown(1)
                withTimeout(30000) { while (service.wineSessions.running) delay(200) }
                assertEquals(null, service.wineSessions.message)
            }
        } finally {
            context.unbindService(connection)
            withContext(Dispatchers.Main) { activity.finish() }
        }
    }
}
