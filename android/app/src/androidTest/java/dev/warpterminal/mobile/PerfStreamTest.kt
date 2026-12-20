package dev.warpterminal.mobile

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import kotlinx.coroutines.flow.produceIn
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class PerfStreamTest {
    @Test fun fragmentedOutputPreservesStylesAndOrder() = runBlocking {
        val stream = ByteArrayOutputStream()
        DataOutputStream(stream).use { writer ->
            writer.writeFrame(JSON_FRAME, """{"type":"started","command":"echo","id":17}""".toByteArray())
            writer.writeFrame(JSON_FRAME, """{"type":"output","text":"中文\n😀","foreground":4294967295,"bold":true}""".toByteArray())
            writer.writeFrame(JSON_FRAME, """{"type":"output","text":"\t","foreground":null,"bold":false}""".toByteArray())
            writer.writeFrame(JSON_FRAME, """{"type":"finished","code":0}""".toByteArray())
        }
        val frames = mutableListOf<BackendEvent>()
        val input = object : ByteArrayInputStream(stream.toByteArray()) {
            override fun read(bytes: ByteArray, offset: Int, length: Int) =
                super.read(bytes, offset, minOf(length, 3))
        }
        DataInputStream(input).readBatches { frames.addAll(it) }
        assertEquals(4, frames.size)
        assertEquals(BackendEvent.Started("echo", 17), frames.first())
        assertEquals(Output("中文\n😀", -1, true), frames[1])
        assertEquals(Output("\t", null, false), frames[2])
        assertEquals(BackendEvent.Finished(0), frames.last())
    }

    @Test fun coalescesOnlyRawFramesBetweenEvents() = runBlocking {
        val stream = ByteArrayOutputStream()
        DataOutputStream(stream).use { writer ->
            fun event(body: String) = writer.writeFrame(JSON_FRAME, body.toByteArray())
            event("""{"command":"run","type":"started"}""")
            repeat(3) { writer.writeFrame(TERMINAL_FRAME, byteArrayOf(it.toByte())) }
            event("""{"type":"line_edit","operation":"backspace","column":null}""")
            event("""{"type":"status_line","text":null}""")
            event("""{"type":"screen","alternate":false}""")
            writer.writeFrame(TERMINAL_FRAME, byteArrayOf(42))
            event("""{"type":"prompt","directory":"/tmp","other":[1]}""")
            event("""{"type":"exit","code":7}""")
        }
        val events = mutableListOf<BackendEvent>()
        DataInputStream(ByteArrayInputStream(stream.toByteArray())).readBatches { events.addAll(it) }
        assertEquals(BackendEvent.Started("run", 0), events[0])
        assertTrue((events[1] as BackendEvent.Terminal).data.contentEquals(byteArrayOf(0, 1, 2)))
        assertEquals(BackendEvent.LineEdit("backspace", 0), events[2])
        assertEquals(BackendEvent.Status(null), events[3])
        assertEquals(BackendEvent.Screen(false), events[4])
        assertTrue((events[5] as BackendEvent.Terminal).data.contentEquals(byteArrayOf(42)))
        assertEquals(BackendEvent.Prompt("/tmp"), events[6])
        assertEquals(BackendEvent.Exit(7), events[7])
    }

    @Test fun skipsFutureFieldsAndReadsFullSizePairs() = runBlocking {
        val stream = ByteArrayOutputStream()
        val raw = ByteArray(32768) { 65 }
        DataOutputStream(stream).use { writer ->
            writer.writeFrame(JSON_FRAME, """{"text":{},"bold":[],"id":1e99,"code":"x","type":"future"}""".toByteArray())
            writer.writeFrame(TERMINAL_FRAME, raw)
            writer.writeFrame(JSON_FRAME, """{"type":"output","text":"${"A".repeat(raw.size)}","bold":false}""".toByteArray())
        }
        val events = mutableListOf<BackendEvent>()
        DataInputStream(ByteArrayInputStream(stream.toByteArray())).readBatches { events.addAll(it) }
        assertEquals(3, events.size)
        assertEquals(BackendEvent.Unknown, events.first())
        assertTrue((events[1] as BackendEvent.Terminal).data.contentEquals(raw))
        assertEquals(String(raw), (events.last() as Output).text)
    }

    @Test fun reopeningDesktopKeepsParsedAppsUntilTheFileChanges() = runBlocking {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val root = java.nio.file.Files.createTempDirectory(context.cacheDir.toPath(), "dock-cache").toFile()
        try {
            val file = File(root, "apps.json")
            file.writeText("""[{"key":"${"c".repeat(64)}","name":"first"}]""")
            val desktop = UmlDesktop(file)
            withTimeout(5000) {
                desktop.updates().first()
                val apps = desktop.snapshot()
                assertTrue(apps.single().umlIconKey == null)
                desktop.updates().first()
                assertTrue(apps === desktop.snapshot())
                file.writeText(file.readText().replace("first", "other"))
                desktop.updates().first()
                assertEquals("other", desktop.snapshot().single().name)
            }
        } finally {
            root.deleteRecursively()
        }
        Unit
    }

    @Test fun desktopTracksReplacementAndRemoval() = runBlocking {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val root = java.nio.file.Files.createTempDirectory(context.cacheDir.toPath(), "desktop-test").toFile()
        val file = File(root, "control/apps.json")
        val desktop = UmlDesktop(file)
        val updates = desktop.updates().produceIn(this)
        try {
            withTimeout(5000) {
                updates.receive()
                assertTrue(file.parentFile!!.isDirectory)
                assertTrue(desktop.snapshot().isEmpty())
                for (name in listOf("aaa", "bbb")) {
                    file.writeText("""[{"key":"${"b".repeat(64)}","name":"$name","icon":"YWJj"}]""")
                    updates.receive()
                    val app = desktop.snapshot().single()
                    assertEquals(name, app.name)
                    assertTrue(requireNotNull(app.umlIconKey).length < 64)
                }
                assertTrue(file.renameTo(File(root, "previous.json")))
                updates.receive()
                assertTrue(desktop.snapshot().isEmpty())
            }
        } finally {
            updates.cancel()
            root.deleteRecursively()
        }
        Unit
    }

    @Test fun hostTopologyIsOptional() {
        val host = UmlHostCpu.read() ?: return
        assertTrue(host.ceiling in 1..host.online)
        host.active?.let { assertTrue(it in 0..host.online) }
    }
}
