package dev.warpterminal.mobile

import kotlinx.coroutines.runBlocking
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.EOFException
import java.io.IOException
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.assertThrows
import org.junit.Test

class FramesTest {
    @Test fun batchesDoNotQueryPipeAvailability() = runBlocking {
        val payload = ByteArray(150000) { it.toByte() }
        val stream = ByteArrayOutputStream()
        DataOutputStream(stream).use { writer ->
            repeat(140) { writer.writeFrame(TERMINAL_FRAME, byteArrayOf(it.toByte())) }
            writer.writeFrame(TERMINAL_FRAME, payload)
        }
        val frames = mutableListOf<BackendEvent.Terminal>()
        val source = object : ByteArrayInputStream(stream.toByteArray()) {
            override fun available(): Int = error("unexpected availability probe")
        }
        DataInputStream(source).readBatches { batch ->
            check(batch.size in 1..128)
            batch.forEach { frames.add(it as BackendEvent.Terminal) }
        }
        assertTrue(frames.size in 3..140)
        assertArrayEquals(ByteArray(140) { it.toByte() }, frames.dropLast(1).flatMap { it.data.asList() }.toByteArray())
        assertArrayEquals(payload, frames.last().data)
    }

    @Test fun fragmentedConsecutiveFrames() {
        val bytes = ByteArrayOutputStream()
        val terminal = "你好".toByteArray()
        DataOutputStream(bytes).apply {
            writeFrame(TERMINAL_FRAME, terminal)
            writeFrame(JSON_FRAME, """{"type":"hello","version":$PROTOCOL_VERSION}""".toByteArray())
        }
        val reader = DataInputStream(object : ByteArrayInputStream(bytes.toByteArray()) {
            override fun read(target: ByteArray, offset: Int, length: Int) =
                super.read(target, offset, minOf(length, 1))
        })
        assertArrayEquals(terminal, reader.readFrame()!!.data)
        assertEquals(JSON_FRAME, reader.readFrame()!!.kind)
        assertNull(reader.readFrame())
    }

    @Test fun rejectsInvalidLengthAndPartialBody() {
        assertThrows(IOException::class.java) {
            DataInputStream(ByteArrayInputStream(byteArrayOf(0, 4, 0, 1))).readFrame()
        }
        assertThrows(EOFException::class.java) {
            DataInputStream(ByteArrayInputStream(byteArrayOf(0, 0, 0, 3, 1, 1))).readFrame()
        }
    }

    @Test fun fileNames() {
        assertEquals("脚本 1.sh", validateFileComponent("脚本 1.sh"))
        for (name in listOf("", ".", "..", "a/b", "a\\b", "\u0000", "字".repeat(81))) {
            assertThrows(IllegalArgumentException::class.java) { validateFileComponent(name) }
        }
    }
}
