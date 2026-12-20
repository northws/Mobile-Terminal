package dev.warpterminal.mobile

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import kotlinx.coroutines.runBlocking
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

    @Test fun hostTopologyIsOptional() {
        val host = UmlHostCpu.read() ?: return
        assertTrue(host.ceiling in 1..host.online)
        host.active?.let { assertTrue(it in 0..host.online) }
    }
}
