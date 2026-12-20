package dev.warpterminal.mobile

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.EOFException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Test

class TerminalFlowTest {
    @Test fun cancellationStopsAfterTheCurrentChunk() = runBlocking {
        val writer = TerminalWriter()
        val stream = object : ByteArrayOutputStream() {
            override fun flush() { writer.cancel() }
        }
        val paste = Frame(TERMINAL_FRAME, ByteArray(32 * 1024))
        assertTrue(writer.offer(paste))
        assertTrue(writer.offer(paste))
        writer.writeTo(DataOutputStream(stream), raw = true)
        assertEquals(4 + 8192, stream.size())
        assertFalse(writer.offer(paste))
    }

    @Test fun partialNextFrameNeverHoldsBackAReply() = runBlocking {
        val stream = ByteArrayOutputStream()
        val sink = DataOutputStream(stream)
        repeat(300) { sink.writeFrame(TERMINAL_FRAME, byteArrayOf(it.toByte())) }
        sink.writeInt(20)
        sink.writeByte(TERMINAL_FRAME)
        val received = mutableListOf<Byte>()
        var batches = 0
        try {
            DataInputStream(ByteArrayInputStream(stream.toByteArray())).readBatches { batch ->
                assertTrue(batch.size in 1..128)
                batches++
                batch.forEach { received.addAll((it as BackendEvent.Terminal).data.asList()) }
            }
            fail()
        } catch (_: EOFException) {}
        assertTrue(batches in 3 until 300)
        assertEquals(List(300) { it.toByte() }, received)
    }

    @Test fun slowSinkKeepsWholePasteAndFollowingInputInOrder() = runBlocking {
        for (raw in listOf(false, true)) {
            val writer = TerminalWriter()
            val entered = CountDownLatch(1)
            val resume = CountDownLatch(1)
            val stream = object : ByteArrayOutputStream() {
                override fun write(b: ByteArray, off: Int, len: Int) {
                    entered.countDown()
                    check(resume.await(5, TimeUnit.SECONDS))
                    super.write(b, off, len)
                }
            }
            val paste = "\u001b[200~" + "汉😀a".repeat(180000) + "\u001b[201~\r"
            val job = launch(Dispatchers.IO) { writer.writeTo(DataOutputStream(stream), raw) }
            fun offer(data: ByteArray) = writer.offer(Frame(TERMINAL_FRAME, data))
            assertFalse(offer(ByteArray(TerminalWriter.MAX_INPUT + 1)))
            assertTrue(offer(paste.toByteArray()))
            assertTrue(entered.await(5, TimeUnit.SECONDS))
            assertFalse(offer(ByteArray(TerminalWriter.MAX_INPUT)))
            assertTrue(offer("next\r".toByteArray()))
            writer.close()
            resume.countDown()
            job.join()
            val result = ByteArrayOutputStream()
            val input = DataInputStream(ByteArrayInputStream(stream.toByteArray()))
            while (input.available() > 0) {
                val bytes = if (raw) ByteArray(input.readInt()).also { input.readFully(it) }
                    else input.readFrame()!!.data
                assertTrue(bytes.size in 1..8192)
                result.write(bytes)
            }
            assertArrayEquals((paste + "next\r").toByteArray(), result.toByteArray())
        }
    }
}
