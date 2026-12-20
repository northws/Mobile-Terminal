package dev.warpterminal.mobile

import android.util.JsonReader
import android.util.JsonToken
import java.io.StringReader
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import java.io.InputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.IOException
import java.nio.charset.StandardCharsets.UTF_8
import org.json.JSONObject

internal const val PROTOCOL_VERSION = 2
internal const val JSON_FRAME = 0
internal const val TERMINAL_FRAME = 1
private const val BATCH_BYTES = 72 * 1024
private const val FRAME_LIMIT = 256 * 1024

internal sealed interface BackendEvent {
    class Terminal(val data: ByteArray) : BackendEvent
    data class Started(val command: String, val id: Long) : BackendEvent
    data class LineEdit(val operation: String, val column: Int) : BackendEvent
    data class Status(val text: String?) : BackendEvent
    data class Prompt(val directory: String?) : BackendEvent
    data class Finished(val code: Int) : BackendEvent
    data class Screen(val alternate: Boolean) : BackendEvent
    data class Exit(val code: Int) : BackendEvent
    object Unknown : BackendEvent
}

private inline fun <T> JsonReader.readNumber(read: JsonReader.() -> T): T? = try {
    read()
} catch (_: NumberFormatException) {
    skipValue()
    null
}

private fun decodeEvent(data: ByteArray): BackendEvent {
    fun invalid(): Nothing = throw IOException("无效的终端事件")
    JsonReader(StringReader(String(data, UTF_8))).use { reader ->
        var type: String? = null
        var text: String? = null
        var foreground: Int? = null
        var bold: Boolean? = null
        var command: String? = null
        var id = 0L
        var operation: String? = null
        var column = 0
        var directory: String? = null
        var code: Int? = null
        var alternate: Boolean? = null
        reader.beginObject()
        while (reader.hasNext()) {
            val key = reader.nextName()
            val token = reader.peek()
            if (token == JsonToken.NULL) {
                reader.nextNull()
                continue
            }
            when (token) {
                JsonToken.STRING -> when (key) {
                    "type" -> type = reader.nextString()
                    "text" -> text = reader.nextString()
                    "command" -> command = reader.nextString()
                    "operation" -> operation = reader.nextString()
                    "directory" -> directory = reader.nextString()
                    else -> reader.skipValue()
                }
                JsonToken.NUMBER -> when (key) {
                    "foreground" -> foreground = reader.readNumber { nextLong().toInt() }
                    "id" -> id = reader.readNumber { nextLong() } ?: 0L
                    "column" -> column = reader.readNumber { nextInt() } ?: 0
                    "code" -> code = reader.readNumber { nextInt() }
                    else -> reader.skipValue()
                }
                JsonToken.BOOLEAN -> when (key) {
                    "bold" -> bold = reader.nextBoolean()
                    "alternate" -> alternate = reader.nextBoolean()
                    else -> reader.skipValue()
                }
                else -> reader.skipValue()
            }
        }
        reader.endObject()
        if (reader.peek() != JsonToken.END_DOCUMENT) invalid()
        return when (type) {
            "output" -> Output(text ?: invalid(), foreground, bold ?: invalid())
            "started" -> BackendEvent.Started(command ?: invalid(), id)
            "line_edit" -> BackendEvent.LineEdit(operation ?: invalid(), column)
            "status_line" -> BackendEvent.Status(text)
            "finished" -> BackendEvent.Finished(code ?: invalid())
            "prompt" -> BackendEvent.Prompt(directory)
            "screen" -> BackendEvent.Screen(alternate ?: invalid())
            "exit" -> BackendEvent.Exit(code ?: invalid())
            null -> invalid()
            else -> BackendEvent.Unknown
        }
    }
}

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

private class FrameBuffer(private val source: InputStream) : InputStream() {
    private val buf = ByteArray(128 * 1024)
    private var count = 0
    private var pos = 0

    fun refill(): Boolean {
        if (pos < count) return true
        pos = 0
        count = source.read(buf).coerceAtLeast(0)
        return count != 0
    }

    override fun read(): Int = if (refill()) buf[pos++].toInt() and 255 else -1

    override fun read(bytes: ByteArray, offset: Int, length: Int): Int {
        if (length == 0) return 0
        if (pos == count && length >= buf.size) return source.read(bytes, offset, length)
        if (!refill()) return -1
        val take = minOf(length, count - pos)
        buf.copyInto(bytes, offset, pos, pos + take)
        pos += take
        return take
    }

    fun completeSize(at: Int = pos): Int {
        if (count - at < 5) return 0
        var length = 0
        for (index in at until at + 4) length = (length shl 8) or (buf[index].toInt() and 255)
        return if (length in 1..FRAME_LIMIT && count - at >= length + 4) length + 4 else 0
    }

    var merged = 0
        private set

    fun terminalBatch(maxFrames: Int, maxBytes: Int): ByteArray? {
        var end = pos
        merged = 0
        while (merged < maxFrames) {
            val size = completeSize(end)
            if (size == 0 || end - pos + size > maxBytes || buf[end + 4].toInt() != TERMINAL_FRAME) break
            end += size
            merged++
        }
        if (merged == 0) return null
        val result = ByteArray(end - pos - merged * 5)
        var offset = 0
        while (pos < end) {
            val size = completeSize()
            buf.copyInto(result, offset, pos + 5, pos + size)
            pos += size
            offset += size - 5
        }
        return result
    }
}

internal suspend fun DataInputStream.readBatches(deliver: suspend (List<BackendEvent>) -> Unit) {
    val buffer = FrameBuffer(this)
    val source = DataInputStream(buffer)
    while (buffer.refill()) {
        val batch = ArrayList<BackendEvent>(16)
        try {
            var bytes = 0
            var frames = 0
            var start = 0L
            do {
                val terminal = buffer.terminalBatch(128 - frames, BATCH_BYTES - bytes)
                if (terminal == null) {
                    val frame = source.readFrame() ?: return
                    if (batch.isEmpty()) start = System.nanoTime()
                    batch.add(if (frame.kind == JSON_FRAME) decodeEvent(frame.data) else BackendEvent.Terminal(frame.data))
                    frames++
                    bytes += frame.data.size + 5
                } else {
                    if (batch.isEmpty()) start = System.nanoTime()
                    batch.add(BackendEvent.Terminal(terminal))
                    frames += buffer.merged
                    bytes += terminal.size + buffer.merged * 5
                }
            } while (frames < 128 && bytes < BATCH_BYTES && System.nanoTime() - start < 2_000_000 &&
                buffer.completeSize() != 0)
        } finally {
            if (batch.isNotEmpty()) deliver(batch)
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
