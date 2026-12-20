package dev.warpterminal.mobile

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
    private data class Token(val high: Long, val low: Long)
    private fun tokenKey(bytes: ByteArray) = java.nio.ByteBuffer.wrap(bytes).let { Token(it.long, it.long) }
    private inner class Lease(val key: Token, val image: Long) : Runnable {
        override fun run() {
            // A stale timeout must never retire a subsequently reused key.
            if (synchronized(lock) { pending.remove(key, this) }) {
                expired.incrementAndGet()
                retireFrame(image, -1)
                slots.release()
            }
        }
    }
    private val pending = mutableMapOf<Token, Lease>()
    // A failure after sending an AHB does not prove that the GPU stopped
    // using it. Hold that Image acquired until its codec has disconnected.
    private val unacknowledged = mutableListOf<Long>()
    private val slots = Semaphore(CAPACITY)
    private val endpoint = LocalSocket()
    private val server: LocalServerSocket
    private val reader: Long
    val surface: android.view.Surface
    private var published = 0
    private val retired = AtomicInteger()
    private val failures = AtomicInteger()
    private val expired = AtomicInteger()
    @Volatile private var closing = false

    private val peers = mutableSetOf<LocalSocket>()
    private val acceptor: Thread
    private val connections = Semaphore(CAPACITY)
    private val forwarded = AtomicInteger()
    private val releases = AtomicInteger()

    init {
        System.loadLibrary("umlvideo")
        reader = createReader(width, height, CAPACITY)
        check(reader != 0L)
        try {
            path.delete()
            endpoint.bind(LocalSocketAddress(path.path, LocalSocketAddress.Namespace.FILESYSTEM))
            server = LocalServerSocket(endpoint.fileDescriptor)
            surface = checkNotNull(readerSurface(reader))
        } catch (e: Exception) {
            deleteReader(reader)
            endpoint.close()
            throw e
        }
        acceptor = thread(isDaemon = true, name = "uml-video-import") {
            while (!closing) {
                val peer = try { server.accept() } catch (_: java.io.IOException) { break }
                val accepted = synchronized(lock) {
                    !closing && connections.tryAcquire() && peers.add(peer)
                }
                if (!accepted) { peer.close(); continue }
                thread(isDaemon = true, name = "uml-video-peer") {
                    try {
                        runCatching { Process.setThreadPriority(Process.THREAD_PRIORITY_DISPLAY) }
                        peer.use { serve(it) }
                    } catch (_: java.io.IOException) { /* renderer disconnected */ }
                    finally {
                        synchronized(lock) { peers.remove(peer) }
                        connections.release()
                    }
                }
            }
        }
    }

    private fun serve(peer: LocalSocket) {
        if (peer.peerCredentials.uid != Process.myUid()) return
        peer.soTimeout = 5000
        val input = DataInputStream(peer.inputStream)
        val token = ByteArray(16)
        val cache = java.nio.ByteBuffer.allocateDirect((16 * 2 + 1) * Long.SIZE_BYTES)
        ParcelFileDescriptor.dup(peer.fileDescriptor).use { socket ->
            while (!closing) {
                input.readFully(token)
                val lease = synchronized(lock) { pending.remove(tokenKey(token)) } ?: return
                listener.removeCallbacks(lease)
                val image = lease.image
                val reply = exchange(image, socket.fd, cache)
                val release = reply.toInt()
                if (release < -1) {
                    synchronized(lock) { unacknowledged.add(image) }
                    failures.incrementAndGet()
                    slots.release()
                    abortDecoder()
                    return
                }
                if (reply ushr 32 != 0L) forwarded.incrementAndGet()
                if (release >= 0) releases.incrementAndGet()
                // Return the native fence to BufferQueue, not a blocking worker.
                retireFrame(image, release)
                retired.incrementAndGet()
                slots.release()
            }
        }
    }

    // Called after releaseOutputBuffer(true). Flush each token before waiting
    // for a new slot, including pictures returned together while draining EOS.
    fun publish(pts: Long, output: DataOutputStream) {
        check(failures.get() == 0 && slots.tryAcquire(4500, TimeUnit.MILLISECONDS))
        var transferred = false
        var image = 0L
        try {
            image = acquireFrame(reader, width, height)
            check(image != 0L)
            val token = ByteArray(16).also(random::nextBytes)
            val key = tokenKey(token)
            val lease = Lease(key, image)
            synchronized(lock) {
                check(!closing && key !in pending)
                check(listener.postDelayed(lease, 4000))
                pending[key] = lease
            }
            transferred = true
            published++
            output.writeInt(16)
            output.writeLong(pts)
            output.write(token)
            output.flush()
        } catch (e: Exception) {
            if (!transferred) {
                if (image != 0L) retireFrame(image, -1)
                slots.release()
            }
            throw e
        }
    }

    override fun close() {
        // The final token may still be on the way to the GPU thread. Keep
        // the broker alive through its lease, never recycle an in-flight image.
        fun abandonReader() {
            // The bridge releases MediaCodec before entering close(). Abandon
            // its queue while the unacknowledged Images are still acquired.
            // The codec has disconnected. No more buffers can be dequeued.
            synchronized(lock) {
                unacknowledged.forEach { retireFrame(it, -1) }
                unacknowledged.clear()
            }
            surface.release()
            deleteReader(reader)
        }
        val drained = slots.tryAcquire(CAPACITY, 5000, TimeUnit.MILLISECONDS)
        // No new peer can escape this snapshot, including a concurrent accept.
        // Shutdown wakes a blocked read even while the JNI duplicate is open.
        val remaining = synchronized(lock) {
            closing = true
            peers.toList()
        }
        runCatching { endpoint.shutdownInput() }
        runCatching { server.close() }
        runCatching { endpoint.close() }
        remaining.forEach { runCatching { it.shutdownInput() } }
        acceptor.join()
        connections.acquireUninterruptibly(CAPACITY)
        path.delete()
        if (drained) abandonReader() else thread(isDaemon = true, name = "uml-video-drain") {
            slots.acquireUninterruptibly(CAPACITY)
            abandonReader()
        }
        android.util.Log.i("UmlMedia", "UMV1 texture published=$published retired=${retired.get()} failed=${failures.get()} expired=${expired.get()} pixel_bytes=0 forwarded=${forwarded.get()} release_fds=${releases.get()}")
    }

    private external fun createReader(width: Int, height: Int, capacity: Int): Long
    private external fun readerSurface(reader: Long): android.view.Surface?
    private external fun deleteReader(reader: Long)
    private external fun acquireFrame(reader: Long, width: Int, height: Int): Long
    private external fun exchange(frame: Long, socket: Int, cache: java.nio.ByteBuffer): Long
    private external fun retireFrame(frame: Long, release: Int)

    companion object {
        private const val CAPACITY = 6
        private val listener = Handler(HandlerThread("uml-video-ready").apply { isDaemon = true; start() }.looper)
    }
}
