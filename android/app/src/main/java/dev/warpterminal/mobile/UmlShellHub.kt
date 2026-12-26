package dev.warpterminal.mobile

import android.net.LocalServerSocket
import android.net.LocalSocket
import android.net.LocalSocketAddress
import android.os.Process
import java.io.Closeable
import java.io.DataInputStream
import java.io.File
import java.io.IOException
import java.util.UUID
import kotlin.concurrent.thread
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.withTimeoutOrNull

internal class UmlShellHub(path: File, private val control: File) : Closeable {
    private val endpoint = LocalSocket()
    private val server: LocalServerSocket
    private class Slot {
        val ready = CompletableDeferred<LocalSocket>()
        var socket: LocalSocket? = null

        fun disconnect() {
            ready.completeExceptionally(IOException("UML 已关闭"))
            runCatching { socket?.shutdownInput() }
            runCatching { socket?.shutdownOutput() }
            runCatching { socket?.close() }
        }
    }
    private val waiting = mutableMapOf<String, Slot>()
    private var stopped = false

    init {
        try {
            endpoint.bind(LocalSocketAddress(path.path, LocalSocketAddress.Namespace.FILESYSTEM))
            server = LocalServerSocket(endpoint.fileDescriptor)
        } catch (error: Exception) {
            endpoint.close()
            throw error
        }
        thread(isDaemon = true, name = "uml-shell") {
            while (true) {
                val peer = try { server.accept() } catch (_: IOException) { break }
                try {
                    if (peer.peerCredentials.uid == Process.myUid()) {
                        peer.soTimeout = 2000
                        val bytes = ByteArray(32)
                        DataInputStream(peer.inputStream).readFully(bytes)
                        peer.soTimeout = 0
                        val accepted = synchronized(this) {
                            val slot = waiting[bytes.toString(Charsets.US_ASCII)]
                            if (slot == null || slot.socket != null || stopped) false else {
                                slot.socket = peer
                                slot.ready.complete(peer)
                            }
                        }
                        if (accepted) continue
                    }
                } catch (_: IOException) {
                }
                runCatching { peer.close() }
            }
        }
    }

    suspend fun connect(signal: () -> Unit, use: suspend (LocalSocket) -> Unit) {
        val ticket = UUID.randomUUID().toString().replace("-", "")
        val request = File(control, "req-shell-$ticket")
        val live = File(control, "live-shell-$ticket")
        val slot = Slot()
        synchronized(this) {
            check(!stopped) { "UML 已关闭" }
            waiting[ticket] = slot
        }
        try {
            check(live.createNewFile() && request.createNewFile()) { "无法请求 Bash" }
            signal()
            val peer = withTimeoutOrNull(15_000) { slot.ready.await() } ?: throw IOException("等待 Bash 连接超时")
            use(peer)
        } finally {
            synchronized(this) { waiting.remove(ticket) }
            slot.disconnect()
            request.delete()
            live.delete()
        }
    }

    @Synchronized override fun close() {
        stopped = true
        waiting.values.forEach { it.disconnect() }
        runCatching { endpoint.shutdownInput() }
        runCatching { server.close() }
        runCatching { endpoint.close() }
    }
}
