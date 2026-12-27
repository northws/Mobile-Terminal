package dev.warpterminal.mobile

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.net.LocalServerSocket
import android.net.LocalSocket
import android.net.LocalSocketAddress
import android.system.Os
import android.system.OsConstants
import java.io.Closeable
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicLong
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch

// Winlator's android_aserver plugin, stream transport. Each Wine prefix has its
// own AF_UNIX socket. Do not enable shared memory without the SysV broker.
internal class WineAudio(container: File) : Closeable {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val file = File(container, "tmp/a")
    private val socket = LocalSocket()
    private val server: LocalServerSocket
    private val clients = ConcurrentHashMap.newKeySet<LocalSocket>()
    val bytesWritten = AtomicLong()
    @Volatile private var closed = false

    init {
        file.delete()
        try {
            socket.bind(LocalSocketAddress(file.path, LocalSocketAddress.Namespace.FILESYSTEM))
            server = LocalServerSocket(socket.fileDescriptor)
        } catch (e: Exception) {
            socket.close()
            throw e
        }
        scope.launch {
            while (!closed) {
                val client = try { server.accept() } catch (_: IOException) { break }
                clients.add(client)
                if (closed || clients.size > 12) {
                    clients.remove(client)
                    client.close()
                    continue
                }
                launch {
                    try {
                        if (client.peerCredentials.uid == android.os.Process.myUid()) playback(client)
                    } catch (_: IOException) {
                        // EOF when Wine closes an endpoint.
                    } catch (_: IllegalArgumentException) {
                        // Reject invalid formats or frame lengths on this stream only.
                    } catch (_: IllegalStateException) {
                        // The current audio device may have been disconnected.
                    } catch (_: UnsupportedOperationException) {
                        // The route may not support this AudioTrack format.
                    } finally {
                        clients.remove(client)
                        runCatching { client.close() }
                    }
                }
            }
        }
    }

    private fun playback(client: LocalSocket) {
        val input = DataInputStream(client.inputStream.buffered())
        val output = DataOutputStream(client.outputStream)
        var track: AudioTrack? = null
        var frameSize = 0
        var frames = 0
        var swap = 0
        var buffer = ByteBuffer.allocate(4096)
        try {
            while (!closed) {
                val code = input.readUnsignedByte()
                val size = Integer.reverseBytes(input.readInt())
                require(size in 0..1048576)
                when (code) {
                    0 -> return
                    1 -> track?.play()
                    2 -> { track?.stop(); track?.flush() }
                    3 -> track?.pause()
                    4, 8 -> {
                        val channels = input.readUnsignedByte()
                        val format = input.readUnsignedByte()
                        val rate = Integer.reverseBytes(input.readInt())
                        require(channels in 1..2 && format in 0..4 && rate in 8000..192000)
                        val mask = if (channels == 1) AudioFormat.CHANNEL_OUT_MONO else AudioFormat.CHANNEL_OUT_STEREO
                        val width = intArrayOf(1, 2, 2, 4, 4)[format]
                        val encoding = when (width) {
                            1 -> AudioFormat.ENCODING_PCM_8BIT
                            2 -> AudioFormat.ENCODING_PCM_16BIT
                            else -> AudioFormat.ENCODING_PCM_FLOAT
                        }
                        val minimum = AudioTrack.getMinBufferSize(rate, mask, encoding)
                        require(minimum > 0)
                        if (code == 8) {
                            // Zero preserves the period negotiated by Wine's ALSA backend.
                            // AudioTrack's byte minimum applies only to the Android buffer.
                            output.writeInt(0)
                            continue
                        }
                        val bufferSize = Integer.reverseBytes(input.readInt())
                        require(bufferSize in 1..1048576)
                        swap = if (format == 2 || format == 4) width else 0
                        frameSize = channels * width
                        frames = 0
                        track?.release()
                        track = AudioTrack.Builder().setAudioAttributes(AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_GAME).build())
                            .setAudioFormat(AudioFormat.Builder().setSampleRate(rate).setEncoding(encoding)
                                .setChannelMask(mask).build())
                            .setBufferSizeInBytes(maxOf(minimum, bufferSize)).build()
                        track.play()
                    }
                    5 -> {
                        val active = checkNotNull(track)
                        require(size % frameSize == 0)
                        if (buffer.capacity() < size) buffer = ByteBuffer.allocate(size)
                        val bytes = buffer.array()
                        input.readFully(bytes, 0, size)
                        if (swap > 0) for (i in 0 until size step swap) bytes.reverse(i, i + swap)
                        // The byte[] overload rejects ENCODING_PCM_FLOAT.
                        buffer.clear().limit(size)
                        while (buffer.hasRemaining()) {
                            val written = active.write(buffer, buffer.remaining(), AudioTrack.WRITE_BLOCKING)
                            if (written <= 0) return
                            bytesWritten.addAndGet(written.toLong())
                        }
                        frames += size / frameSize
                    }
                    6 -> track?.flush()
                    7 -> output.writeInt(Integer.reverseBytes(frames))
                    else -> return
                }
            }
        } finally { track?.release() }
    }

    override fun close() {
        closed = true
        scope.cancel()
        runCatching { Os.shutdown(socket.fileDescriptor, OsConstants.SHUT_RDWR) }
        runCatching { socket.close() }
        clients.forEach { runCatching { it.close() } }
        file.delete()
    }
}
