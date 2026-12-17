package dev.warpterminal.mobile

import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.IOException
import java.nio.charset.StandardCharsets.UTF_8
import org.json.JSONObject

internal const val PROTOCOL_VERSION = 2
internal const val JSON_FRAME = 0
internal const val TERMINAL_FRAME = 1
private const val FRAME_LIMIT = 256 * 1024

internal data class Frame(val kind: Int, val data: ByteArray) {
    private var parsed: JSONObject? = null
    fun json() = parsed ?: JSONObject(String(data, UTF_8)).also { parsed = it }
}

internal fun DataInputStream.readFrame(): Frame? {
    val first = read()
    if (first < 0) return null
    val size = (first shl 24) or (readUnsignedByte() shl 16) or
        (readUnsignedByte() shl 8) or readUnsignedByte()
    if (size !in 1..FRAME_LIMIT) throw IOException("无效的终端消息长度")
    val kind = readUnsignedByte()
    if (kind != JSON_FRAME && kind != TERMINAL_FRAME) throw IOException("未知的终端消息类型")
    return Frame(kind, ByteArray(size - 1).also { readFully(it) })
}

internal fun DataOutputStream.writeFrame(kind: Int, bytes: ByteArray) {
    require(bytes.size < FRAME_LIMIT)
    writeInt(bytes.size + 1)
    writeByte(kind)
    write(bytes)
    flush()
}

internal fun DataOutputStream.writeEvent(type: String, modify: JSONObject.() -> Unit = {}) {
    writeFrame(JSON_FRAME, JSONObject().put("type", type).apply(modify).toString().toByteArray(UTF_8))
}

// Only peek when the buffered stream already has a complete header.
// A partial next frame must never delay a terminal query or prompt.
private fun DataInputStream.nextFrameReady(): Boolean {
    if (!markSupported() || available() < 4) return false
    mark(4)
    val length = readInt()
    reset()
    return length in 1..FRAME_LIMIT && available() >= length + 4
}

internal suspend fun DataInputStream.readBatches(deliver: suspend (List<Frame>) -> Unit) {
    val batch = ArrayList<Frame>(128)
    while (true) {
        try {
            var bytes = 0
            var start = 0L
            do {
                val frame = readFrame() ?: return
                if (batch.isEmpty()) start = System.nanoTime()
                if (frame.kind == JSON_FRAME) frame.json() // parse once, on IO
                batch.add(frame)
                bytes += frame.data.size + 5
            } while (batch.size < 128 && bytes < 32768 && System.nanoTime() - start < 2_000_000 &&
                nextFrameReady())
        } finally {
            if (batch.isNotEmpty()) deliver(batch)
            batch.clear()
        }
    }
}

// One reservation covers a complete paste (including delimiters and Enter).
// The single consumer suspends production of more chunks while the pipe is
// blocked. Charge in-flight writes and small object overhead to the same cap.
internal class TerminalWriter {
    private val queue = Channel<Frame>(Channel.UNLIMITED)
    @Volatile private var cancelled = false
    private var reserved = 0

    @Synchronized fun offer(frame: Frame): Boolean {
        val overhead = 128
        val limit = MAX_INPUT + if (frame.kind == JSON_FRAME) 65536 else overhead
        if (frame.data.size > limit - reserved - overhead) return false
        if (!queue.trySend(frame.copy(data = frame.data.copyOf())).isSuccess) return false
        reserved += frame.data.size + overhead
        return true
    }

    fun close() { queue.close() }
    fun cancel() {
        cancelled = true
        queue.cancel()
    }

    suspend fun writeTo(sink: DataOutputStream, raw: Boolean) {
        for (frame in queue) {
            try {
                if (frame.kind == TERMINAL_FRAME) {
                    for (offset in frame.data.indices step 8192) {
                        currentCoroutineContext().ensureActive()
                        if (cancelled) return
                        val count = minOf(8192, frame.data.size - offset)
                        sink.writeInt(count + if (raw) 0 else 1)
                        if (!raw) sink.writeByte(TERMINAL_FRAME)
                        sink.write(frame.data, offset, count)
                        sink.flush()
                    }
                } else if (!raw) sink.writeFrame(frame.kind, frame.data)
                else {
                    val resize = frame.json()
                    if (resize.optString("type") != "resize") continue
                    sink.writeInt(0)
                    sink.writeShort(resize.getInt("columns"))
                    sink.writeShort(resize.getInt("rows"))
                    sink.flush()
                }
            } finally {
                synchronized(this) { reserved -= frame.data.size + 128 }
            }
        }
    }

    companion object { const val MAX_INPUT = 4 * 1024 * 1024 }
}
