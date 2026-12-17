package dev.warpterminal.mobile

import android.graphics.ImageFormat
import android.hardware.HardwareBuffer
import android.media.Image
import android.media.ImageReader
import android.net.LocalServerSocket
import android.net.LocalSocket
import android.net.LocalSocketAddress
import android.os.Handler
import android.os.HandlerThread
import android.os.ParcelFileDescriptor
import android.os.Process
import androidx.annotation.RequiresApi
import java.io.Closeable
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.security.SecureRandom
import java.time.Duration
import java.util.concurrent.Executors
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread

/** The guest receives opaque single-use names. AHBs and fences only travel
 * over this app-private Android socket to a renderer with the same UID. */
@RequiresApi(33)
internal class UmlVideoTextures(private val path: File, private val width: Int, private val height: Int,
                                private val abortDecoder: () -> Unit) : Closeable {
    private val random = SecureRandom()
    private val lock = Any()
    private val pending = mutableMapOf<List<Byte>, Image>()
    // A failure after sending an AHB does not prove that the GPU stopped
    // using it. Hold that Image acquired until its codec has disconnected.
    private val unacknowledged = mutableListOf<Image>()
    private val available = Semaphore(0)
    private val slots = Semaphore(CAPACITY)
    private val endpoint = LocalSocket()
    private val server: LocalServerSocket
    private val reader: ImageReader
    val surface get() = reader.surface
    private var published = 0
    private val retired = AtomicInteger()
    private val failures = AtomicInteger()
    private val expired = AtomicInteger()
    @Volatile private var closing = false

    init {
        System.loadLibrary("umlvideo")
        reader = ImageReader.newInstance(width, height, ImageFormat.PRIVATE, CAPACITY, HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE)
        try {
            reader.setOnImageAvailableListener({ available.release() }, listener)
            path.delete()
            endpoint.bind(LocalSocketAddress(path.path, LocalSocketAddress.Namespace.FILESYSTEM))
            server = LocalServerSocket(endpoint.fileDescriptor)
        } catch (e: Exception) {
            reader.close()
            endpoint.close()
            throw e
        }
        thread(isDaemon = true, name = "uml-video-import") {
            while (!closing) {
                val peer = try { server.accept() } catch (_: java.io.IOException) { break }
                try {
                    peer.soTimeout = 2000
                    if (peer.peerCredentials.uid == Process.myUid()) {
                        val token = ByteArray(16)
                        DataInputStream(peer.inputStream).readFully(token)
                        val image = synchronized(lock) { pending.remove(token.toList()) }
                        if (image != null) {
                            retire.execute { consume(peer, image) }
                            continue
                        }
                    }
                } catch (_: java.io.IOException) { /* a cancelled import */ }
                runCatching { peer.close() }
            }
        }
    }

    private fun consume(peer: LocalSocket, image: Image) {
        var recyclable = true
        try {
            image.fence.use { if (it.isValid) check(it.await(Duration.ofSeconds(2))) }
            val crop = image.cropRect
            val out = DataOutputStream(peer.outputStream)
            out.writeInt(crop.left)
            out.writeInt(crop.top)
            out.writeInt(width)
            out.writeInt(height)
            checkNotNull(image.hardwareBuffer).use { buffer ->
                ParcelFileDescriptor.dup(peer.fileDescriptor).use { socket ->
                    recyclable = false
                    check(sendAndWait(buffer, socket.fd))
                    recyclable = true
                }
            }
            retired.incrementAndGet()
        } catch (_: Exception) {
            failures.incrementAndGet()
        } finally {
            runCatching { peer.close() }
            try {
                if (recyclable) {
                    image.close()
                } else {
                    synchronized(lock) { unacknowledged.add(image) }
                    abortDecoder()
                }
            } finally {
                slots.release()
            }
        }
    }

    // Called after releaseOutputBuffer(true). Flush each token before waiting
    // for a new slot, including pictures returned together while draining EOS.
    fun publish(pts: Long, output: DataOutputStream) {
        check(failures.get() == 0 && slots.tryAcquire(4500, TimeUnit.MILLISECONDS))
        var transferred = false
        var image: Image? = null
        try {
            check(available.tryAcquire(1500, TimeUnit.MILLISECONDS))
            image = checkNotNull(reader.acquireNextImage())
            val frame = image
            val crop = frame.cropRect
            check(crop.width() == width && crop.height() == height)
            val token = ByteArray(16).also(random::nextBytes)
            val key = token.toList()
            synchronized(lock) {
                check(!closing && key !in pending)
                pending[key] = frame
            }
            transferred = true
            listener.postDelayed({
                synchronized(lock) { pending.remove(key) }?.let {
                    expired.incrementAndGet()
                    it.close()
                    slots.release()
                }
            }, 4000)
            published++
            output.writeInt(16)
            output.writeLong(pts)
            output.write(token)
            output.flush()
        } catch (e: Exception) {
            if (!transferred) { image?.close(); slots.release() }
            throw e
        }
    }

    override fun close() {
        // The final token may still be on the way to the GPU thread. Keep
        // the broker alive through its lease, never recycle an in-flight image.
        fun abandonReader() {
            // The bridge releases MediaCodec before entering close(). Abandon
            // its queue while the unacknowledged Images are still acquired.
            reader.close()
            synchronized(lock) { unacknowledged.clear() }
        }
        val drained = slots.tryAcquire(CAPACITY, 5000, TimeUnit.MILLISECONDS)
        closing = true
        runCatching { endpoint.shutdownInput() }
        runCatching { server.close() }
        runCatching { endpoint.close() }
        path.delete()
        reader.setOnImageAvailableListener(null, null)
        if (drained) abandonReader() else thread(isDaemon = true, name = "uml-video-drain") {
            slots.acquireUninterruptibly(CAPACITY)
            abandonReader()
        }
        android.util.Log.i("UmlMedia", "UMV1 texture published=$published retired=${retired.get()} failed=${failures.get()} expired=${expired.get()} pixel_bytes=0")
    }

    private external fun sendAndWait(buffer: HardwareBuffer, socket: Int): Boolean

    companion object {
        private const val CAPACITY = 6
        private val listener = Handler(HandlerThread("uml-video-ready").apply { isDaemon = true; start() }.looper)
        private val retire = Executors.newFixedThreadPool(3) { r -> Thread(r, "uml-video-release").apply { isDaemon = true } }
    }
}
