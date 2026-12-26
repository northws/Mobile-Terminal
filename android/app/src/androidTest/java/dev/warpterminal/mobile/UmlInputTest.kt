package dev.warpterminal.mobile

import android.content.ClipData
import android.content.ClipboardManager
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.hardware.input.InputManager
import android.os.Build
import android.os.Bundle
import android.os.IBinder
import android.os.SystemClock
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import androidx.test.core.app.ActivityScenario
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

class UmlInputTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val context = instrumentation.targetContext

    private suspend fun await(label: String, seconds: Int = 40, check: () -> Boolean) {
        instrumentation.sendStatus(2, Bundle().apply { putString("checking", label) })
        withTimeout(seconds * 1000L) {
            while (!withContext(Dispatchers.Main) { check() }) delay(150)
        }
    }

    private fun find(view: View, window: String): GraphicsView? {
        if (view is GraphicsView && view.windowId == window && view.hasWindowFocus() &&
            view.width > 0 && view.height > 0 && view.holder.surface.isValid) return view
        if (view is ViewGroup) for (index in 0 until view.childCount) {
            find(view.getChildAt(index), window)?.let { return it }
        }
        return null
    }

    private fun chord(view: GraphicsView, code: Int) {
        val inputs = context.getSystemService(InputManager::class.java)
        val keyboard = inputs.inputDeviceIds.asList().mapNotNull(inputs::getInputDevice).firstOrNull {
            it.isExternal && it.supportsSource(InputDevice.SOURCE_KEYBOARD) && it.supportsSource(InputDevice.SOURCE_TOUCHPAD)
        }
        val time = SystemClock.uptimeMillis()
        for (key in listOf(KeyEvent.KEYCODE_CTRL_LEFT, code, -code, -KeyEvent.KEYCODE_CTRL_LEFT)) {
            val action = if (key > 0) KeyEvent.ACTION_DOWN else KeyEvent.ACTION_UP
            val event = KeyEvent(time, time, action, kotlin.math.abs(key), 0, 0,
                keyboard?.id ?: -1, 0, 0, InputDevice.SOURCE_KEYBOARD)
            if (view.touchpad && keyboard != null) assertTrue(view.dispatchKeyEventPreIme(event))
            else assertTrue(view.dispatchKeyEvent(event))
        }
    }

    private fun pad(view: GraphicsView, action: Int, offset: Float = 0f, pair: Boolean = false) {
        val count = if (pair) 2 else 1
        val time = SystemClock.uptimeMillis()
        val event = MotionEvent.obtain(time, time, action, count,
            Array(count) { index -> MotionEvent.PointerProperties().apply {
                id = index
                toolType = MotionEvent.TOOL_TYPE_FINGER
            } },
            Array(count) { index -> MotionEvent.PointerCoords().apply {
                x = 40f + offset + 100f * index
                y = 40f
            } }, 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHPAD, 0)
        assertTrue(view.onTouchEvent(event))
        event.recycle()
    }

    @Test fun sessionsAndLogin() = runBlocking {
        assumeTrue(InstrumentationRegistry.getArguments().getString("umlInput") == "true")
        assumeTrue(context.packageName.endsWith(".beta.preview"))
        val testDisk = File(context.filesDir, "input-test")
        if (!testDisk.exists()) {
            check(!File(context.filesDir, "uml/debian.ext4").exists())
            check(testDisk.createNewFile())
        }
        val result = CompletableDeferred<TerminalService>()
        val connection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName, binder: IBinder) {
                result.complete((binder as TerminalService.LocalBinder).service)
            }
            override fun onServiceDisconnected(name: ComponentName) = Unit
        }
        val intent = Intent(context, TerminalService::class.java)
        check(context.bindService(intent, connection, Context.BIND_AUTO_CREATE))
        val service = result.await()
        service.awaitInitialCheck()
        val runtime = service.uml
        check(!runtime.running())
        val scenario = ActivityScenario.launch(MainActivity::class.java)
        try {
            withContext(Dispatchers.Main) {
                service.chooseBackend(LinuxBackendChoice.UML, UmlResources(4, 2048))
                runtime.setWaylandWhileStopped(true)
            }
            if (!runtime.installed()) {
                context.startForegroundService(intent.setAction(TerminalService.INSTALL))
                await("install", 260) { service.installation == Installation.Ready }
            }
            val console = withContext(Dispatchers.Main) {
                service.addTab()
                service.tabs.single()
            }
            await("boot", 75) { runtime.hasSessionTools() && console.ready }
            val cancelled = withContext(Dispatchers.Main) {
                val id = service.addTab()
                service.tabs.single { it.id == id }.also { service.closeTab(it) }
            }
            await("cancel pending shell") { cancelled.exited && runtime.running() }
            val shells = withContext(Dispatchers.Main) {
                List(2) {
                    val id = service.addTab()
                    service.tabs.single { it.id == id }
                }
            }
            await("independent connections") { shells.all { it.ready } }
            val downloads = File(runtime.home, "Downloads/input-test").apply { mkdirs() }
            fun send(tab: TerminalTab, command: String) = tab.input((command + "\r").toByteArray())
            for ((index, shell) in shells.withIndex()) {
                File(downloads, "pty$index").delete()
                withContext(Dispatchers.Main) {
                    shell.resize(81 + index, 23 + index, 8, 16)
                    send(shell, "export QA=$index; { tty; stty size; echo \$QA; } > /host/Downloads/input-test/pty$index")
                }
            }
            val results = shells.indices.map { File(downloads, "pty$it") }
            await("PTY geometry") { results.all { it.exists() && it.readLines().size == 3 } }
            assertEquals(2, results.map { it.readLines()[0] }.distinct().size)
            for ((index, path) in results.withIndex()) {
                assertEquals(listOf("${23 + index} ${81 + index}", index.toString()), path.readLines().drop(1))
            }
            withContext(Dispatchers.Main) { send(shells[0], "exit") }
            await("exit one shell") { shells[0].exited && runtime.running() && shells[1].running }
            withContext(Dispatchers.Main) {
                service.closeTab(shells[0])
                send(console, "exit")
            }
            val resumed = File(downloads, "resumed").apply { delete() }
            delay(1200)
            withContext(Dispatchers.Main) { send(console, "touch /host/Downloads/input-test/resumed") }
            await("console resumes with active shell", 15) { resumed.exists() && shells[1].running }
            val page = File(downloads, "index.html")
            val clipboard = context.getSystemService(ClipboardManager::class.java)
            val beforeShell = clipboard.primaryClip
            try {
                await("focused Bash") { shells[1].grids.any { it.hasFocus() && it.hasWindowFocus() } }
                val pasted = File(downloads, "shell-paste").apply { delete() }
                val text = "echo Bash-中文 > /host/Downloads/input-test/shell-paste"
                clipboard.setPrimaryClip(ClipData.newPlainText("input-test", text))
                withContext(Dispatchers.Main) {
                    val grid = shells[1].grids.first { it.hasFocus() && it.hasWindowFocus() }
                    val keys = KeyEvent.META_CTRL_ON or KeyEvent.META_SHIFT_ON
                    val event = KeyEvent(0, 0, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_V, 0, keys)
                    assertTrue(grid.dispatchKeyEvent(event))
                    send(shells[1], "")
                }
                await("Bash clipboard paste") { pasted.exists() && pasted.readText().trim() == "Bash-中文" }
                withContext(Dispatchers.Main) { send(shells[1], "printf '\\033]52;c;QmFzaC1RQQ==\\007'") }
                await("Bash OSC 52") { clipboard.primaryClip?.getItemAt(0)?.text?.toString() == "Bash-QA" }
            } finally {
                if (beforeShell != null) clipboard.setPrimaryClip(beforeShell) else clipboard.clearPrimaryClip()
            }
            page.writeText("""
                <meta charset="utf-8"><title>input-test</title>
                <textarea autofocus style="width:95vw;height:65vh"></textarea><div style="height:500vh"></div>
                <script>
                if(location.search==='?state=a%2Bb&code=qa') document.title='login-ready';
                if(location.search==='?return=again') document.title='second-login';
                const editor=document.querySelector('textarea');
                editor.addEventListener('input',()=>{
                    if(editor.value==='test-中文') {
                        editor.value='Linux-中文';
                        editor.select();
                        document.title='pasted';
                    }
                });
                document.addEventListener('contextmenu',event=>{event.preventDefault();document.title='right-click'});
                document.addEventListener('pointermove',event=>{if(event.buttons&1)document.title='dragging'});
                let wheels=0;
                onwheel=event=>document.title=++wheels===1?'scrolled':'gesture-scroll';
                onclick=event=>document.title='clicked';
                </script>
            """.trimIndent())
            File(downloads, "login.js").writeText("""
                const {app, shell, BrowserWindow} = require('electron');
                app.whenReady().then(async () => {
                    const window = new BrowserWindow({width:640,height:400});
                    await window.loadURL('data:text/html,<title>login-start</title>');
                    await shell.openExternal('http://127.0.0.1:18487/?state=a%2Bb&code=qa');
                });
                app.on('window-all-closed', () => app.quit());
            """.trimIndent())
            val handler = File(downloads, "handler").apply { delete() }
            File(downloads, "handler.py").writeText("""
                import ctypes as ct
                gio = ct.CDLL('libgio-2.0.so.0')
                gio.g_app_info_get_default_for_uri_scheme.restype = ct.c_void_p
                gio.g_app_info_get_id.argtypes = [ct.c_void_p]
                gio.g_app_info_get_id.restype = ct.c_char_p
                app = gio.g_app_info_get_default_for_uri_scheme(b'https')
                print(gio.g_app_info_get_id(app).decode() if app else 'none')
            """.trimIndent())
            withContext(Dispatchers.Main) {
                service.graphics.prepare(enableX11 = false)
                service.graphics.activate()
                runtime.startWayland()
                send(shells[1], "cd /host/Downloads/input-test")
                send(shells[1], "python3 -m http.server 18487 --bind 127.0.0.1 >/dev/null 2>&1 &")
                send(shells[1], "python3 handler.py >handler")
                send(shells[1], "uml-wayland /opt/electron/electron --ozone-platform=wayland " +
                    "--disable-gpu --ipc-connection-timeout=300 /host/Downloads/input-test/login.js")
            }
            await("GIO HTTPS handler") { handler.length() > 0 }
            assertEquals("uml-browser.desktop", handler.readText().trim())
            fun title(value: String) = service.graphics.tabs.any { it.title.contains(value) }
            await("Electron login window", 60) { title("login-start") }
            await("Chromium login redirect", 75) { title("login-ready") }
            val browser = withContext(Dispatchers.Main) {
                service.graphics.tabs.single { it.title.contains("login-ready") }
            }
            await("Chromium selected", 10) { service.selected == browser.id }
            lateinit var view: GraphicsView
            await("browser focused") {
                var found = false
                scenario.onActivity { activity ->
                    find(activity.window.decorView, browser.windowId)?.let { view = it; found = true }
                }
                found
            }
            val saved = clipboard.primaryClip
            try {
                delay(2000)
                withContext(Dispatchers.Main) {
                    val time = SystemClock.uptimeMillis()
                    for (action in listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP)) {
                        val event = MotionEvent.obtain(time, time, action, view.width / 2f, view.height / 2f, 0)
                        event.source = InputDevice.SOURCE_MOUSE
                        view.onTouchEvent(event)
                        event.recycle()
                    }
                }
                await("text field click", 12) { title("clicked") }
                clipboard.setPrimaryClip(ClipData.newPlainText("input-test", "test-中文"))
                delay(800)
                assertEquals("test-中文", LinuxClipboard.fetch())
                withContext(Dispatchers.Main) { chord(view, KeyEvent.KEYCODE_V) }
                await("Android to Chromium", 12) { title("pasted") }
                withContext(Dispatchers.Main) {
                    view.touchpad = true
                    chord(view, KeyEvent.KEYCODE_C)
                }
                await("Chromium to Android", 12) { LinuxClipboard.read(view) == "Linux-中文" }
                withContext(Dispatchers.Main) { view.clipboardSync = false }
                assertEquals(null, LinuxClipboard.fetch())
                LinuxClipboard.mirror("disabled")
                delay(300)
                assertEquals("Linux-中文", LinuxClipboard.read(view))
                withContext(Dispatchers.Main) { view.clipboardSync = true }
            } finally {
                if (saved != null) clipboard.setPrimaryClip(saved) else clipboard.clearPrimaryClip()
            }
            withContext(Dispatchers.Main) {
                pad(view, MotionEvent.ACTION_DOWN)
                pad(view, MotionEvent.ACTION_UP)
            }
            await("touchpad left click", 12) { title("clicked") }
            delay(400)
            withContext(Dispatchers.Main) {
                pad(view, MotionEvent.ACTION_DOWN)
                val second = 1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT
                pad(view, MotionEvent.ACTION_POINTER_DOWN or second, pair = true)
                pad(view, MotionEvent.ACTION_POINTER_UP or second, pair = true)
                pad(view, MotionEvent.ACTION_UP)
            }
            await("touchpad right click", 12) { title("right-click") }
            withContext(Dispatchers.Main) {
                pad(view, MotionEvent.ACTION_DOWN)
                pad(view, MotionEvent.ACTION_UP)
                pad(view, MotionEvent.ACTION_DOWN)
                pad(view, MotionEvent.ACTION_MOVE, 80f)
                pad(view, MotionEvent.ACTION_MOVE, 145f)
            }
            await("touchpad drag", 12) { title("dragging") }
            withContext(Dispatchers.Main) {
                pad(view, MotionEvent.ACTION_UP, 145f)
                val time = SystemClock.uptimeMillis()
                val scroll = MotionEvent.obtain(time, time, MotionEvent.ACTION_SCROLL, 1,
                    arrayOf(MotionEvent.PointerProperties().apply { toolType = MotionEvent.TOOL_TYPE_FINGER; id = 0 }),
                    arrayOf(MotionEvent.PointerCoords().apply {
                        x = view.width / 2f
                        y = view.height / 2f
                        setAxisValue(MotionEvent.AXIS_VSCROLL, -1f)
                    }), 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_MOUSE, 0)
                view.onGenericMotionEvent(scroll)
                scroll.recycle()
            }
            await("touchpad scroll", 12) { title("scrolled") }
            if (Build.VERSION.SDK_INT >= 34) {
                delay(250)
                withContext(Dispatchers.Main) {
                    val down = SystemClock.uptimeMillis()
                    for (action in listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE, MotionEvent.ACTION_UP)) {
                        val event = checkNotNull(MotionEvent.obtain(down, SystemClock.uptimeMillis(), action, 1,
                            arrayOf(MotionEvent.PointerProperties().apply { id = 0; toolType = MotionEvent.TOOL_TYPE_FINGER }),
                            arrayOf(MotionEvent.PointerCoords().apply {
                                x = view.width / 2f
                                y = view.height / 2f
                                if (action == MotionEvent.ACTION_MOVE) setAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_Y_DISTANCE, 100f)
                            }), 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_MOUSE, view.display.displayId,
                            0, MotionEvent.CLASSIFICATION_TWO_FINGER_SWIPE))
                        assertTrue(event.isTouchpadScroll())
                        assertTrue(view.onGenericMotionEvent(event))
                        event.recycle()
                    }
                }
                await("two-finger scroll axis", 12) { title("gesture-scroll") }
            }
            withContext(Dispatchers.Main) {
                send(console, "xdg-open 'http://127.0.0.1:18487/?return=again'")
            }
            await("login with Chromium running") {
                service.graphics.tabs.any { it.id != browser.id && it.id == service.selected && it.title.contains("second-login") }
            }
            withContext(Dispatchers.Main) {
                service.graphics.tabs.toList().forEach(service.graphics::close)
            }
            await("close Electron and Chromium", 20) { service.graphics.tabs.isEmpty() }
            withContext(Dispatchers.Main) { service.closeTab(shells[1]) }
            await("close tab") { shells[1].exited && runtime.running() }
        } finally {
            withContext(Dispatchers.Main) {
                service.graphics.tabs.toList().forEach(service.graphics::close)
                service.tabs.toList().filterNot { it.mainConsole }.forEach(service::closeTab)
            }
            if (runtime.booted()) {
                delay(1500)
                runtime.request(UmlAction.SHUTDOWN)
                await("poweroff", 85) { !runtime.running() }
            }
            scenario.close()
            context.unbindService(connection)
        }
    }
}
