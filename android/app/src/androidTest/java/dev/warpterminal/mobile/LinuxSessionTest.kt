package dev.warpterminal.mobile

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.DataInputStream
import java.io.DataOutputStream
import java.nio.file.Files
import java.security.MessageDigest
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class LinuxSessionTest {
    @Test fun terminalGridDrawsOnlyInsideItsTab() = runBlocking {
        withContext(Dispatchers.Main) {
            val context = InstrumentationRegistry.getInstrumentation().targetContext
            val grid = TerminalGrid(context, TerminalTab(1, LinuxEnvironment(context), this) {}, 14)
            grid.layout(0, 0, 40, 24)
            val bitmap = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888)
            val canvas = Canvas(bitmap)
            canvas.drawColor(Color.MAGENTA)
            canvas.translate(8f, 16f)
            grid.draw(canvas)

            assertEquals(Color.MAGENTA, bitmap.getPixel(24, 8))
            assertEquals(Color.MAGENTA, bitmap.getPixel(24, 48))
            assertNotEquals(Color.MAGENTA, bitmap.getPixel(24, 24))
        }
    }

    @Test fun gridFontChangeResizesTheExistingEmulatorAtFixedBounds() = runBlocking {
        withContext(Dispatchers.Main) {
            val context = InstrumentationRegistry.getInstrumentation().targetContext
            val tab = TerminalTab(1, LinuxEnvironment(context), this) {}
            val grid = TerminalGrid(context, tab, 14)
            grid.layout(0, 0, 480, 320)
            val columns = tab.emulator.mColumns
            val rows = tab.emulator.mRows
            grid.setFontPixels(20)
            assertTrue(tab.emulator.mColumns < columns)
            assertTrue(tab.emulator.mRows < rows)
            grid.setFontPixels(14)
            assertEquals(columns, tab.emulator.mColumns)
            assertEquals(rows, tab.emulator.mRows)
        }
    }

    @Test fun runningBlockAcceptsMultipleRepliesAndAnEmptyEnter() = runBlocking {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val linux = LinuxEnvironment(context)
        linux.install { _, _ -> }
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
        val ended = CompletableDeferred<Unit>()
        val tab = withContext(Dispatchers.Main) { TerminalTab(1, linux, scope) { ended.complete(Unit) }.also { it.start() } }

        suspend fun await(condition: () -> Boolean) = withTimeout(15_000) {
            withContext(Dispatchers.Main) { while (!condition()) delay(25) }
        }

        fun output() = tab.blocks.lastOrNull()?.lines.orEmpty().joinToString("") { it.text }

        try {
            await { tab.ready }
            withContext(Dispatchers.Main) {
                tab.draft = "read -r -p 'Continue? [Y/n] ' answer; read -r -p 'Use default? [Y/n] ' choice; " +
                    "printf 'RESULT=<%s,%s>\\n' \"\$answer\" \"\${choice:-default}\""
                tab.submit()
            }
            await { tab.running && output().contains("Continue? [Y/n]") }
            withContext(Dispatchers.Main) {
                tab.replyDraft = "n"
                tab.sendReply()
            }
            await { tab.running && output().contains("Use default? [Y/n]") }
            withContext(Dispatchers.Main) {
                assertEquals("", tab.replyDraft)
                tab.sendReply()
            }
            await { tab.ready }
            withContext(Dispatchers.Main) {
                assertEquals(1, tab.blocks.size)
                assertEquals(0, tab.blocks.single().code)
                assertTrue(output().contains("RESULT=<n,default>"))
                tab.draft = "printf 'keep\\nAPT 0%%'; sleep 0.1; printf '\\r\\033[KAPT 100%%\\n'"
                tab.submit()
            }
            await { tab.ready && tab.blocks.size == 2 }
            withContext(Dispatchers.Main) {
                assertEquals("keep\nAPT 100%\n", output())
                tab.draft = "seq 1 10000"
                tab.submit()
            }
            await { tab.ready && tab.blocks.size == 3 }
            val expected = (1..10000).joinToString("") { "$it\n" }
            withContext(Dispatchers.Main) {
                assertEquals(expected, output())
                assertEquals(48, tab.blocks.last().lines.size)
                assertTrue(!tab.blocks.last().truncated)
                tab.draft = "printf '中AB\\033[3GX\\n'"
                tab.submit()
            }
            await { tab.ready && tab.blocks.size == 4 }
            withContext(Dispatchers.Main) {
                assertEquals("中XB\n", output())
                tab.draft = "x".repeat(TerminalWriter.MAX_INPUT + 1)
                tab.submit()
                assertTrue(tab.ready && tab.inputWarning != null && !tab.exited)
                assertEquals(TerminalWriter.MAX_INPUT + 1, tab.draft.length)
                tab.draft = "echo alive"
                tab.submit()
            }
            await { tab.ready && tab.blocks.size == 5 }
            // Hold the slave idle long enough to saturate the old 128-frame
            // queue. Verify every UTF-8 byte, including the final Enter.
            val paste = "汉😀a".repeat(180_000)
            val bytes = (paste + "\r").toByteArray()
            val digest = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }
            withContext(Dispatchers.Main) {
                assertEquals("alive\n", output())
                assertEquals(null, tab.inputWarning)
                tab.draft = "saved=\$(stty -g); stty raw -echo; echo READING; sleep 0.4; " +
                    "head -c ${bytes.size} | sha256sum; stty \"\$saved\""
                tab.submit()
            }
            await { tab.running && output().contains("READING") }
            withContext(Dispatchers.Main) {
                tab.paste(paste)
                tab.input(byteArrayOf(13))
                assertEquals(null, tab.inputWarning)
            }
            await { tab.ready && tab.blocks.size == 6 }
            withContext(Dispatchers.Main) {
                assertTrue(output().contains(digest))
                assertEquals(0, tab.blocks.last().code)
                assertTrue(!tab.exited)
            }
        } finally {
            withContext(Dispatchers.Main) { tab.close() }
            if (withTimeoutOrNull(3_000) { ended.await() } == null) {
                withContext(Dispatchers.Main) { tab.terminate() }
            }
            scope.cancel()
        }
    }

    @Test fun debianAndIndependentBashSessions() = runBlocking {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val linux = LinuxEnvironment(context)
        linux.install { _, _ -> }
        assertTrue(linux.installed())
        linux.installSudo()
        assertTrue(linux.sudoInstalled())
        val first = Session(linux.spawn())
        val second = Session(linux.spawn())
        first.use {
            second.use {
                first.handshake()
                second.handshake()
                assertEquals("Debian", first.command("id -un", 0).trim())
                assertTrue(first.command("id -u", 0).trim().toInt() > 0)
                assertEquals("0", first.command("sudo -n id -u", 0).trim())
                assertEquals("Debian", second.command("whoami", 0).trim())
                assertEquals("Debian", first.command("whoami", 0).trim())
                val searchPath = first.command("printf %s \"\$PATH\"", 0).split(':')
                assertTrue(searchPath.containsAll(listOf("$DEBIAN_HOME/.local/bin", "$DEBIAN_HOME/.opencode/bin")))
                assertEquals("$DEBIAN_HOME\n", first.command("printf '%s\\n' \"\$HOME\"", 0))
                assertEquals("$DEBIAN_HOME\n", first.command("getent passwd Debian | cut -d: -f6", 0))
                assertEquals("你好\n", first.command("printf '你好\\n' | cat", 0))
                first.command("false", 1)
                first.command("export WARP_DEVICE_TEST=one", 0)
                assertEquals("one", first.command("printf %s \"\$WARP_DEVICE_TEST\"", 0))
                assertEquals("", second.command("printf %s \"\$WARP_DEVICE_TEST\"", 0))
                first.input("sleep 30\r")
                first.until("started")
                Thread.sleep(150)
                first.input("\u0003")
                val end = first.until("prompt").single { it.getString("type") == "finished" }
                assertEquals(130, end.getInt("code"))
            }
        }
    }

    @Test fun legacyHomeAndShortcutDirectoryShareTheExistingFiles() = runBlocking {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val linux = LinuxEnvironment(context)
        linux.install { _, _ -> }
        val folder = Files.createTempDirectory(linux.home.toPath(), "窗口 测试 ").toFile()
        val fixture = folder.resolve(".中文").apply { writeText("已有文件") }
        val start = "$DEBIAN_HOME/${folder.name}"
        try {
            Session(linux.spawn(start)).use { session ->
                session.handshake(start)
                assertEquals("已有文件", session.command("cat .中文", 0))
                assertEquals("已有文件", session.command("cat '/home/warp/${folder.name}/.中文'", 0))
                assertEquals("$DEBIAN_HOME\n", session.command("cd ~ && pwd", 0))
            }
            fixture.delete()
            assertTrue(folder.delete())
            Session(linux.spawn(start)).use { it.handshake(fallback = true) }
        } finally {
            fixture.delete()
            folder.delete()
        }
    }

    private class Session(private val child: Process) : AutoCloseable {
        private val source = DataInputStream(child.inputStream.buffered())
        private val sink = DataOutputStream(child.outputStream.buffered())
        private val timeout = Executors.newSingleThreadScheduledExecutor()

        init { timeout.schedule({ child.destroyForcibly() }, 70, TimeUnit.SECONDS) }

        fun input(text: String) = sink.writeFrame(TERMINAL_FRAME, text.toByteArray())

        fun handshake(directory: String = DEBIAN_HOME, fallback: Boolean = false) {
            val hello = until("hello").single()
            assertEquals(PROTOCOL_VERSION, hello.getInt("version"))
            assertEquals(fallback, hello.getBoolean("directory_fallback"))
            assertEquals(directory, until("prompt").last().getString("directory"))
        }

        fun command(command: String, exitCode: Int): String {
            input("$command\r")
            val events = until("prompt")
            assertEquals(1, events.count { it.getString("type") == "started" })
            assertEquals(exitCode, events.single { it.getString("type") == "finished" }.getInt("code"))
            return events.filter { it.getString("type") == "output" }.joinToString("") { it.getString("text") }
        }

        fun until(type: String): List<JSONObject> = buildList {
            while (true) {
                val frame = requireNotNull(source.readFrame()) { "Unexpected EOF before $type" }
                if (frame.kind != JSON_FRAME) continue
                val event = frame.json()
                add(event)
                if (event.getString("type") == type) break
            }
        }

        override fun close() {
            try {
                if (child.isAlive) sink.writeEvent("close")
                sink.close()
                if (!child.waitFor(2, TimeUnit.SECONDS)) child.destroyForcibly()
            } finally {
                source.close()
                timeout.shutdownNow()
            }
        }
    }
}
