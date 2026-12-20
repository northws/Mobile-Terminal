package dev.warpterminal.mobile

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.util.Base64
import android.os.FileObserver
import android.util.LruCache
import kotlinx.coroutines.channels.awaitClose
import kotlinx.coroutines.flow.callbackFlow
import kotlinx.coroutines.flow.conflate
import kotlinx.coroutines.flow.flowOn
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import java.io.File
import java.io.FileInputStream
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONArray

internal val umlDesktopKey = Regex("[0-9a-f]{64}")

internal class UmlDesktop(private val file: File) {
    private data class Stamp(val inode: Long, val modified: android.system.StructTimespec,
        val changed: android.system.StructTimespec, val size: Long, val revision: Long)
    private val revision = java.util.concurrent.atomic.AtomicLong()
    private var previous: Stamp? = null
    private var apps = emptyList<LinuxApp>()
    private val lock = Mutex()
    val icons = LruCache<String, Bitmap>(64)

    fun updates() = callbackFlow {
        val parent = requireNotNull(file.parentFile)
        check(parent.isDirectory || parent.mkdirs() || parent.isDirectory)
        val mask = FileObserver.MOVED_TO or FileObserver.MOVED_FROM or FileObserver.DELETE or FileObserver.CLOSE_WRITE
        val watcher = object : FileObserver(parent, mask) {
            override fun onEvent(event: Int, path: String?) {
                if (path == file.name || event and 0x4000 != 0) {
                    revision.incrementAndGet()
                    trySend(Unit)
                }
            }
        }
        watcher.startWatching()
        trySend(Unit)
        awaitClose { watcher.stopWatching() }
    }.conflate().flowOn(Dispatchers.IO)

    suspend fun snapshot(): List<LinuxApp> = withContext(Dispatchers.IO) {
        lock.withLock { read() }
    }

    private fun read(): List<LinuxApp> {
        val version = revision.get()
        val fd = try {
            Os.open(file.path, OsConstants.O_RDONLY or OsConstants.O_NOFOLLOW or OsConstants.O_NONBLOCK, 0)
        } catch (error: ErrnoException) {
            if (error.errno != OsConstants.ENOENT) throw error
            previous = null
            apps = emptyList()
            return apps
        }
        try {
            val stat = Os.fstat(fd)
            require(OsConstants.S_ISREG(stat.st_mode) && stat.st_size in 2L..8L * 1024 * 1024)
            val stamp = Stamp(stat.st_ino, stat.st_mtim, stat.st_ctim, stat.st_size, version)
            if (stamp == previous) return apps
            val bytes = ByteArray(stat.st_size.toInt())
            java.io.DataInputStream(FileInputStream(fd)).use { it.readFully(bytes) }
            val rows = JSONArray(String(bytes, Charsets.UTF_8))
            require(rows.length() <= 512)
            val seen = mutableSetOf<String>()
            apps = buildList {
                for (i in 0 until rows.length()) {
                    val row = rows.getJSONObject(i)
                    val id = row.getString("key")
                    val name = row.getString("name").trim()
                    if (!umlDesktopKey.matches(id) || !seen.add(id) || name.length !in 1..240 ||
                        name.any { it.isISOControl() }) continue
                    val builtin = when (row.optString("builtin")) {
                        "Chromium" -> Builtin.Chromium
                        "Mousepad" -> Builtin.Mousepad
                        else -> null
                    }
                    add(LinuxApp(id, name, null, umlPng = row.optString("icon").takeIf { it.length <= 110000 }
                        .orEmpty(), umlBuiltin = builtin, desktopRendering = DesktopRendering.parse(row.optString("rendering"))))
                }
            }
            previous = stamp
            return apps
        } finally {
            Os.close(fd)
        }
    }
}

internal fun decodeUmlIcon(encoded: String): Bitmap? {
    if (encoded.isEmpty()) return null
    val bytes = try { Base64.decode(encoded, Base64.NO_WRAP) } catch (_: IllegalArgumentException) { return null }
    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
    if (bounds.outMimeType != "image/png" || bounds.outWidth !in 1..128 || bounds.outHeight !in 1..128) return null
    return BitmapFactory.decodeByteArray(bytes, 0, bytes.size)
}
