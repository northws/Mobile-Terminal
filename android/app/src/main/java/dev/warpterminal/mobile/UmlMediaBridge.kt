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

/** One video stream and one independent VA-API decoder per guest. Only the UID's private umnetx relay connects here. */
internal class UmlMediaBridge(private val path: File, private val player: UmlVideoPlayer) : Closeable {
    private val endpoint = LocalSocket()
    private val server: LocalServerSocket
    @Volatile private var stopped = false
    private val clients = mutableSetOf<LocalSocket>()
    private val videoSlot = UmlMediaSlot()
    private val vaSlot = UmlMediaSlot()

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
                val accepted = synchronized(clients) { !stopped && clients.size < 4 && clients.add(peer) }
                if (!accepted) {
                    runCatching { peer.close() }
                    continue
                }
                thread(isDaemon = true, name = "uml-avc-stream") {
                    try {
                        if (!stopped && peer.peerCredentials.uid == Process.myUid()) {
                            peer.soTimeout = 15_000
                            val input = DataInputStream(peer.inputStream.buffered())
                            require(input.readInt() == 0x554d5631) // UMV1, big endian
                            val mode = input.readInt()
                            val slot = if (mode in 7..8) vaSlot else videoSlot
                            val header = Header(input.readInt(), input.readInt(), input.readInt(), input.readInt())
                            val output = DataOutputStream(peer.outputStream.buffered())
                            val admission = slot.acquire()
                            if (admission == UmlMediaSlot.Admission.READY) {
                                try {
                                    if (mode == 6) runCatching { Process.setThreadPriority(Process.THREAD_PRIORITY_DISPLAY) }
                                    if (!stopped) stream(peer, mode, input, output, header, slot)
                                } finally { slot.release() }
                            } else if (!stopped) {
                                output.writeInt(admission.response)
                                output.flush()
                            }
                        }
                    } catch (error: Exception) {
                        if (!stopped && error !is java.io.EOFException) {
                            android.util.Log.w("UmlMedia", "Stream closed (${error.javaClass.simpleName})")
                        }
                    } finally {
                        runCatching { peer.close() }
                        synchronized(clients) { clients.remove(peer) }
                    }
                }
            }
        }
    }

    override fun close() {
        stopped = true
        videoSlot.close()
        vaSlot.close()
        synchronized(clients) { clients.toList() }.forEach { peer ->
            runCatching { peer.shutdownInput() }
            runCatching { peer.shutdownOutput() }
            runCatching { peer.close() }
        }
        runCatching { endpoint.shutdownInput() }
        runCatching { server.close() }
        runCatching { endpoint.close() }
    }

    private data class Header(val width: Int, val height: Int, val fps: Int, val rate: Int)

    private fun stream(peer: LocalSocket, mode: Int, input: DataInputStream, output: DataOutputStream,
                       header: Header, decoder: UmlMediaSlot) {
        require(mode in 1..8 && (mode !in 5..6 || android.os.Build.VERSION.SDK_INT >= 33))
        // Synchronous progressive AVC for VA-API. No decoder reordering or
        // pending frames may cross an EndPicture response in this mode.
        val lowDelay = mode in 7..8
        require(!lowDelay || android.os.Build.VERSION.SDK_INT >= 30)
        val encode = mode == 1
        val play = mode == 3 || mode == 5
        val texture = mode == 6
        val (width, height, fps, rate) = header
        require(width in 64..1920 && height in 64..1080 && (width or height) and 1 == 0)
        require(fps in 1..60 && rate in 64_000..20_000_000)
        val mime = MediaFormat.MIMETYPE_VIDEO_AVC
        val codecInfo = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.first { info ->
            info.isEncoder == encode && info.isHardwareAccelerated && !info.isSoftwareOnly &&
                mime in info.supportedTypes && info.getCapabilitiesForType(mime).let { caps ->
                    (!lowDelay || caps.isFeatureSupported("low-latency")) &&
                    (play || texture || COLOR_FormatYUV420Flexible in caps.colorFormats) && caps.videoCapabilities?.isSizeSupported(width, height) == true
                }
        }
        val name = codecInfo.name
        val fmt = MediaFormat.createVideoFormat(mime, width, height).apply {
            if (!play && !texture) setInteger(MediaFormat.KEY_COLOR_FORMAT, COLOR_FormatYUV420Flexible)
            if (lowDelay && android.os.Build.VERSION.SDK_INT >= 30) setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
            if (texture || lowDelay) {
                setInteger(MediaFormat.KEY_PRIORITY, 0)
                val ceiling = runCatching {
                    codecInfo.getCapabilitiesForType(mime).videoCapabilities
                        ?.getSupportedFrameRatesFor(width, height)?.upper?.toFloat()
                }.getOrNull() ?: fps.toFloat()
                setFloat(MediaFormat.KEY_OPERATING_RATE, maxOf(fps * 2f, 120f).coerceAtMost(ceiling))
            }
            if (encode) {
                setInteger(MediaFormat.KEY_BIT_RATE, rate)
                setInteger(MediaFormat.KEY_FRAME_RATE, fps)
                setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
                setInteger(MediaFormat.KEY_PROFILE, AVCProfileBaseline)
            } else setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, MAX_PACKET)
        }
        val codec = MediaCodec.createByCodecName(name)
        val video = if (play) UmlVideo(width.toFloat() / height) {
            runCatching { peer.shutdownInput() }
        } else null
        var hardware: UmlVideoOutput? = null
        var textures: UmlVideoTextures? = null
        try {
            if (texture && android.os.Build.VERSION.SDK_INT >= 33) {
                textures = try {
                    UmlVideoTextures(File(path.parentFile, "textures.sock"), width, height) {
                        // A lost release acknowledgment makes this decoder unsafe to continue.
                        runCatching { peer.shutdownInput() }
                    }
                } catch (e: LinkageError) {
                    // Let the client reconnect in mode 4 before it queues any input.
                    throw IOException("Texture bridge unavailable", e)
                }
            }
            if (video != null) player.begin(video)
            val target = video?.awaitSurface()
            if (mode == 5 && android.os.Build.VERSION.SDK_INT >= 33) {
                hardware = UmlHardwareVideo(checkNotNull(video), width, height)
            }
            val surface = textures?.surface ?: hardware?.surface ?: target
            try {
                codec.configure(fmt, surface, null, if (encode) MediaCodec.CONFIGURE_FLAG_ENCODE else 0)
            } catch (failure: RuntimeException) {
                if (!texture && !lowDelay) throw failure
                codec.reset()
                fmt.setFloat(MediaFormat.KEY_OPERATING_RATE, fps.toFloat())
                codec.configure(fmt, surface, null, 0)
            }
            val rendered = java.util.concurrent.atomic.AtomicInteger()
            if (mode == 3) codec.setOnFrameRenderedListener({ _, _, _ -> rendered.incrementAndGet() },
                android.os.Handler(android.os.Looper.getMainLooper()))
            codec.start()
            val id = codec.name.toByteArray(Charsets.US_ASCII)
            output.writeInt(id.size)
            output.write(id)
            output.flush()
            pump(codec, input, output, encode, width, height, fps, video, hardware?.committed ?: rendered, mode == 4 || texture, hardware, textures, lowDelay, mode == 8, peer, decoder)
        } finally {
            decoder.retiring()
            try { codec.release() } finally {
                try { hardware?.close(); textures?.close() } finally {
                    if (video != null) player.end(video)
                }
            }
        }
    }

    private fun pump(codec: MediaCodec, input: DataInputStream, output: DataOutputStream,
                     encode: Boolean, w: Int, h: Int, fps: Int, video: UmlVideo?,
                     rendered: java.util.concurrent.atomic.AtomicInteger, timed: Boolean, hardware: UmlVideoOutput?, textures: UmlVideoTextures?, lowDelay: Boolean, nv12: Boolean,
                     peer: LocalSocket, decoder: UmlMediaSlot) {
        val frame = ByteArray(if (video == null && textures == null) w * h * 3 / 2 else 0)
        var pixelBytes = 0L
        var nextFrame = 0L
        var submitted = 0
        val packet = ByteArray(MAX_PACKET)
        // Output can arrive before MediaCodec accepts the next compressed packet.
        val scratch = ByteArray(w * 2)
        val info = MediaCodec.BufferInfo()
        var index = 0L
        while (!stopped) {
            check(video?.cancelled != true)
            // Extend VA idle time only, never the deadline for a partial packet.
            val size = if (lowDelay && input.available() == 0) {
                peer.soTimeout = 60_000
                val first = try { input.readUnsignedByte() } finally { peer.soTimeout = 15_000 }
                (first shl 24) or (input.readUnsignedByte() shl 16) or input.readUnsignedShort()
            } else input.readInt()
            val end = size == 0
            require(end || if (encode) size == frame.size else size in 1..packet.size)
            // UMV1 modes 4 and 6 carry a signed microsecond PTS after each nonempty
            // length, in both directions. The decoder may reorder pictures.
            val pts = if (timed && !end) input.readLong() else index++ * 1_000_000L / fps
            val data = if (encode) frame else packet
            input.readFully(data, 0, size)
            var queued = false
            var delivered = false
            val deadline = SystemClock.elapsedRealtime() + if (lowDelay) 1500 else 10_000
            while (!stopped && SystemClock.elapsedRealtime() < deadline) {
                if (!queued) {
                    val slot = codec.dequeueInputBuffer(0)
                    if (slot >= 0) {
                        if (!end && encode) {
                            checkNotNull(codec.getInputImage(slot)).use { transfer(it, frame, w, h, scratch, true) }
                        } else if (!end) checkNotNull(codec.getInputBuffer(slot)).put(data, 0, size)
                        codec.queueInputBuffer(slot, 0, size, pts,
                            if (end) MediaCodec.BUFFER_FLAG_END_OF_STREAM else 0)
                        queued = true
                    }
                }
                val poll = queued && !end && !lowDelay
                val slot = codec.dequeueOutputBuffer(info, if (poll) 0 else if (!queued) 1_000 else 5_000)
                if (slot == MediaCodec.INFO_TRY_AGAIN_LATER && poll) break
                if (slot == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED && !encode) {
                    val format = codec.outputFormat
                    require(format.getInteger(MediaFormat.KEY_WIDTH) in w..1920 &&
                        format.getInteger(MediaFormat.KEY_HEIGHT) in h..1088)
                }
                if (slot < 0) continue
                if (textures != null && info.size > 0) {
                    codec.releaseOutputBuffer(slot, true)
                    textures.publish(info.presentationTimeUs, output)
                } else if (video != null && info.size > 0) {
                    // Pace decoded pictures in display order. Keep only one scheduled
                    // frame ahead so the codec's output queue can drain at EOS.
                    nextFrame = maxOf(nextFrame, System.nanoTime())
                    while (nextFrame - System.nanoTime() > 5_000_000L) {
                        check(!stopped && !video.cancelled)
                        java.util.concurrent.locks.LockSupport.parkNanos(minOf(2_000_000L, nextFrame - System.nanoTime()))
                    }
                    check(!stopped && !video.cancelled)
                    if (hardware != null) {
                        codec.releaseOutputBuffer(slot, true)
                        hardware.present()
                    } else codec.releaseOutputBuffer(slot, nextFrame)
                    nextFrame += 1_000_000_000L / fps
                    submitted++
                } else try {
                    if (info.size > 0) {
                        if (encode) {
                            require(info.size <= packet.size)
                            checkNotNull(codec.getOutputBuffer(slot)).get(packet, 0, info.size)
                            output.writeInt(info.size)
                            output.write(packet, 0, info.size)
                        } else {
                            checkNotNull(codec.getOutputImage(slot)).use { transfer(it, frame, w, h, scratch, nv12 = nv12) }
                            if (lowDelay) {
                                check(info.presentationTimeUs == pts && !end && queued)
                                delivered = true
                            }
                            output.writeInt(frame.size)
                            if (timed) output.writeLong(info.presentationTimeUs)
                            output.write(frame)
                            if (timed) pixelBytes += frame.size
                        }
                    }
                } finally {
                    codec.releaseOutputBuffer(slot, false)
                }
                if (delivered) break
                if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) {
                    require(end && queued)
                    if (timed && textures == null) android.util.Log.i("UmlMedia", "UMV1 I420 ${w}x$h pixel_bytes=$pixelBytes")
                    if (video != null) {
                        val until = SystemClock.elapsedRealtime() + 1500
                        while (!video.cancelled && !stopped && rendered.get() < submitted &&
                            SystemClock.elapsedRealtime() < until) Thread.sleep(10)
                        val count = rendered.get()
                        check(!video.cancelled && !stopped && count in 1..submitted)
                        if (hardware != null) {
                            android.util.Log.i("UmlMedia", "AHB submitted=$submitted committed=$count pixel_bytes=0")
                            Thread.sleep(1000L / fps)
                        }
                        output.writeInt(8)
                        output.writeInt(submitted)
                        output.writeInt(count)
                    }
                    decoder.retiring()
                    output.writeInt(0)
                    output.flush()
                    return
                }
            }
            check(queued && !end && !stopped && (!lowDelay || delivered) && SystemClock.elapsedRealtime() < deadline)
            output.writeInt(0)
            output.flush()
        }
    }

    // I420 on the wire. Android may use padded rows or interleaved chroma planes.
    private fun transfer(image: Image, frame: ByteArray, w: Int, h: Int, scratch: ByteArray, encode: Boolean = false, nv12: Boolean = false) {
        val crop = image.cropRect
        require(image.format == ImageFormat.YUV_420_888 && crop.width() == w && crop.height() == h)
        var offset = 0
        val planes = image.planes
        planes.forEachIndexed { i, plane ->
            if (nv12 && i == 2) return@forEachIndexed
            val buffer = plane.buffer
            val scale = if (i == 0) 1 else 2
            val stride = plane.pixelStride
            val width = w / scale
            val start = buffer.position() + crop.left / scale * stride + crop.top / scale * plane.rowStride
            if (nv12 && i == 1) {
                val other = planes[2]
                val otherStart = other.buffer.position() + crop.left / scale * other.pixelStride + crop.top / scale * other.rowStride
                copyUmlChroma(buffer, start, plane.rowStride, stride, other.buffer, otherStart,
                    other.rowStride, other.pixelStride, width, h / scale, frame, offset, scratch)
                offset += w * (h / scale)
                return@forEachIndexed
            }
            if (!encode) {
                copyUmlPlane(buffer, start, plane.rowStride, stride, width, h / scale,
                    frame, offset, scratch)
                offset += width * (h / scale)
                return@forEachIndexed
            }
            for (row in 0 until h / scale) {
                val base = start + row * plane.rowStride
                if (stride == 1) {
                    buffer.position(base)
                    buffer.put(frame, offset, width)
                } else {
                    // Preserve the companion samples on interleaved UV planes.
                    val size = (width - 1) * stride + 1
                    val rowBytes = if (size <= scratch.size) scratch else ByteArray(size)
                    buffer.position(base)
                    buffer.get(rowBytes, 0, size)
                    for (x in 0 until width) rowBytes[x * stride] = frame[offset + x]
                    buffer.position(base)
                    buffer.put(rowBytes, 0, size)
                }
                offset += width
            }
        }
        check(offset == frame.size)
    }

    private companion object { const val MAX_PACKET = 4 * 1024 * 1024 }
}
