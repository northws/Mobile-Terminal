package dev.warpterminal.mobile

import android.graphics.ImageFormat
import android.media.Image
import android.media.MediaCodec
import android.media.MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Flexible
import android.media.MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline
import android.media.MediaCodecList
import android.media.MediaFormat
import android.net.LocalServerSocket
import android.net.LocalSocket
import android.net.LocalSocketAddress
import android.os.Process
import android.os.SystemClock
import java.io.Closeable
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.io.IOException
import kotlin.concurrent.thread

/** One bounded AVC stream per guest. Only the UID's private umnetx relay connects here. */
internal class UmlMediaBridge(path: File) : Closeable {
    private val endpoint = LocalSocket()
    private val server: LocalServerSocket
    @Volatile private var stopped = false
    @Volatile private var client: LocalSocket? = null

    init {
        try {
            endpoint.bind(LocalSocketAddress(path.path, LocalSocketAddress.Namespace.FILESYSTEM))
            server = LocalServerSocket(endpoint.fileDescriptor)
        } catch (failure: Exception) {
            endpoint.close()
            throw failure
        }
        thread(isDaemon = true, name = "uml-avc") {
            while (!stopped) {
                val peer = try { server.accept() } catch (_: IOException) { break }
                client = peer
                try {
                    if (!stopped && peer.peerCredentials.uid == Process.myUid()) {
                        peer.soTimeout = 15_000
                        stream(DataInputStream(peer.inputStream.buffered()), DataOutputStream(peer.outputStream.buffered()))
                    }
                } catch (error: Exception) {
                    if (!stopped && error !is java.io.EOFException) {
                        android.util.Log.w("UmlMedia", "Stream closed (${error.javaClass.simpleName})")
                    }
                } finally {
                    runCatching { peer.close() }
                    client = null
                }
            }
        }
    }

    override fun close() {
        stopped = true
        runCatching { client?.shutdownInput() }
        runCatching { client?.shutdownOutput() }
        runCatching { client?.close() }
        runCatching { endpoint.shutdownInput() }
        runCatching { server.close() }
        runCatching { endpoint.close() }
    }

    private fun stream(input: DataInputStream, output: DataOutputStream) {
        require(input.readInt() == 0x554d5631) // UMV1, big endian
        val encode = when (input.readInt()) { 1 -> true; 2 -> false; else -> return }
        val width = input.readInt()
        val height = input.readInt()
        val fps = input.readInt()
        val rate = input.readInt()
        require(width in 64..1920 && height in 64..1080 && (width or height) and 1 == 0)
        require(fps in 1..60 && rate in 64_000..20_000_000)
        val mime = MediaFormat.MIMETYPE_VIDEO_AVC
        val name = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.first { info ->
            info.isEncoder == encode && info.isHardwareAccelerated && !info.isSoftwareOnly &&
                mime in info.supportedTypes && info.getCapabilitiesForType(mime).let { caps ->
                    COLOR_FormatYUV420Flexible in caps.colorFormats && caps.videoCapabilities?.isSizeSupported(width, height) == true
                }
        }.name
        val fmt = MediaFormat.createVideoFormat(mime, width, height).apply {
            setInteger(MediaFormat.KEY_COLOR_FORMAT, COLOR_FormatYUV420Flexible)
            if (encode) {
                setInteger(MediaFormat.KEY_BIT_RATE, rate)
                setInteger(MediaFormat.KEY_FRAME_RATE, fps)
                setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
                setInteger(MediaFormat.KEY_PROFILE, AVCProfileBaseline)
            } else setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, MAX_PACKET)
        }
        val codec = MediaCodec.createByCodecName(name)
        try {
            codec.configure(fmt, null, null, if (encode) MediaCodec.CONFIGURE_FLAG_ENCODE else 0)
            codec.start()
            val id = codec.name.toByteArray(Charsets.US_ASCII)
            output.writeInt(id.size)
            output.write(id)
            output.flush()
            pump(codec, input, output, encode, width, height, fps)
        } finally {
            codec.release()
        }
    }

    private fun pump(codec: MediaCodec, input: DataInputStream, output: DataOutputStream,
                     encode: Boolean, w: Int, h: Int, fps: Int) {
        val frame = ByteArray(w * h * 3 / 2)
        val packet = ByteArray(MAX_PACKET)
        val info = MediaCodec.BufferInfo()
        var index = 0L
        while (!stopped) {
            val size = input.readInt()
            val end = size == 0
            require(end || if (encode) size == frame.size else size in 1..packet.size)
            val data = if (encode) frame else packet
            input.readFully(data, 0, size)
            var queued = false
            val deadline = SystemClock.elapsedRealtime() + 10_000
            while (!stopped && SystemClock.elapsedRealtime() < deadline) {
                if (!queued) {
                    val slot = codec.dequeueInputBuffer(5_000)
                    if (slot >= 0) {
                        if (!end && encode) {
                            checkNotNull(codec.getInputImage(slot)).use { transfer(it, frame, w, h, true) }
                        } else if (!end) checkNotNull(codec.getInputBuffer(slot)).put(data, 0, size)
                        codec.queueInputBuffer(slot, 0, size, index++ * 1_000_000L / fps,
                            if (end) MediaCodec.BUFFER_FLAG_END_OF_STREAM else 0)
                        queued = true
                    }
                }
                val slot = codec.dequeueOutputBuffer(info, if (queued && !end) 0 else 5_000)
                if (slot == MediaCodec.INFO_TRY_AGAIN_LATER && queued && !end) break
                if (slot == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED && !encode) {
                    val format = codec.outputFormat
                    require(format.getInteger(MediaFormat.KEY_WIDTH) in w..1920 &&
                        format.getInteger(MediaFormat.KEY_HEIGHT) in h..1088)
                }
                if (slot < 0) continue
                try {
                    if (info.size > 0) {
                        if (encode) {
                            require(info.size <= packet.size)
                            checkNotNull(codec.getOutputBuffer(slot)).get(packet, 0, info.size)
                            output.writeInt(info.size)
                            output.write(packet, 0, info.size)
                        } else {
                            checkNotNull(codec.getOutputImage(slot)).use { transfer(it, frame, w, h, false) }
                            output.writeInt(frame.size)
                            output.write(frame)
                        }
                    }
                } finally {
                    codec.releaseOutputBuffer(slot, false)
                }
                if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) {
                    require(end && queued)
                    output.writeInt(0)
                    output.flush()
                    return
                }
            }
            check(queued && !end && !stopped && SystemClock.elapsedRealtime() < deadline)
            output.writeInt(0)
            output.flush()
        }
    }

    // I420 on the wire. Android may use padded rows or interleaved chroma planes.
    private fun transfer(image: Image, frame: ByteArray, w: Int, h: Int, toCodec: Boolean) {
        val crop = image.cropRect
        require(image.format == ImageFormat.YUV_420_888 && crop.width() == w && crop.height() == h)
        var offset = 0
        image.planes.forEachIndexed { i, plane ->
            val buffer = plane.buffer
            val scale = if (i == 0) 1 else 2
            val stride = plane.pixelStride
            val width = w / scale
            val start = buffer.position() + crop.left / scale * stride + crop.top / scale * plane.rowStride
            for (row in 0 until h / scale) {
                val base = start + row * plane.rowStride
                if (stride == 1) {
                    buffer.position(base)
                    if (toCodec) buffer.put(frame, offset, width) else buffer.get(frame, offset, width)
                } else for (x in 0 until width) {
                    val pos = base + x * stride
                    if (toCodec) buffer.put(pos, frame[offset + x]) else frame[offset + x] = buffer.get(pos)
                }
                offset += width
            }
        }
        check(offset == frame.size)
    }

    private companion object { const val MAX_PACKET = 4 * 1024 * 1024 }
}
