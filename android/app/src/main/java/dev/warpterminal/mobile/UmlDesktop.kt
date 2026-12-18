package dev.warpterminal.mobile

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.util.Base64
import java.io.File
import java.io.FileInputStream
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONArray

internal val umlDesktopKey = Regex("[0-9a-f]{64}")

// The guest publishes by atomic rename. While the dock is open, poll the
// inode on IO and only parse a new snapshot when the file is replaced.
internal class UmlDesktop(private val file: File) {
    private var previous: Triple<Long, Long, Long>? = null

    suspend fun changes(): List<LinuxApp>? = withContext(Dispatchers.IO) {
        val fd = try {
            Os.open(file.path, OsConstants.O_RDONLY or OsConstants.O_NOFOLLOW or OsConstants.O_NONBLOCK, 0)
        } catch (error: ErrnoException) {
            if (error.errno != OsConstants.ENOENT) throw error
            previous = null
            return@withContext emptyList()
        }
        try {
            val stat = Os.fstat(fd)
            require(OsConstants.S_ISREG(stat.st_mode) && stat.st_size in 2L..8L * 1024 * 1024)
            val stamp = Triple(stat.st_ino, stat.st_mtime, stat.st_size)
            if (stamp == previous) return@withContext null
            val bytes = ByteArray(stat.st_size.toInt())
            java.io.DataInputStream(FileInputStream(fd)).use { it.readFully(bytes) }
            val rows = JSONArray(String(bytes, Charsets.UTF_8))
            require(rows.length() <= 512)
            val seen = mutableSetOf<String>()
            val apps = buildList {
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
            apps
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
