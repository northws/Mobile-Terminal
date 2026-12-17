package dev.warpterminal.mobile

import android.net.LocalServerSocket
import android.net.LocalSocket
import android.net.LocalSocketAddress
import android.os.Process
import java.io.Closeable
import java.io.File
import java.io.IOException
import java.util.concurrent.ArrayBlockingQueue
import kotlin.concurrent.thread

// No commands cross this channel. Each wake scans all durable markers.
internal class UmlWake(path: File) : Closeable {
    private val endpoint = LocalSocket()
    private val server: LocalServerSocket
    private val pending = ArrayBlockingQueue<Unit>(1)
    @Volatile private var stopped = false
    @Volatile private var client: LocalSocket? = null

    init {
        try {
            endpoint.bind(LocalSocketAddress(path.path, LocalSocketAddress.Namespace.FILESYSTEM))
            server = LocalServerSocket(endpoint.fileDescriptor)
        } catch (error: Exception) {
            endpoint.close()
            throw error
        }
        thread(isDaemon = true, name = "uml-wake") {
            while (!stopped) {
                val peer = try { server.accept() } catch (_: IOException) { break }
                client = peer
                try {
                    if (!stopped && peer.peerCredentials.uid == Process.myUid()) {
                        peer.soTimeout = 2000
                        val sink = peer.outputStream
                        while (!stopped) {
                            pending.take()
                            if (!stopped) sink.write(1)
                        }
                    }
                } catch (_: IOException) {
                    // The marker is still present on reconnect.
                } finally {
                    runCatching { peer.close() }
                    client = null
                }
            }
        }
    }

    fun signal() { pending.offer(Unit) }

    override fun close() {
        stopped = true
        signal()
        runCatching { client?.shutdownOutput() }
        runCatching { client?.close() }
        runCatching { endpoint.shutdownInput() }
        runCatching { server.close() }
        runCatching { endpoint.close() }
    }
}
