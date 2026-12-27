package dev.warpterminal.mobile

import java.io.File
import java.io.InputStream
import java.net.URL
import java.security.MessageDigest
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import javax.net.ssl.HttpsURLConnection
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

internal class WineAsset(spec: String) {
    private val fields = spec.split(',')
    val path = fields[0]
    val name = path.substringAfterLast('/')
    val bytes = fields[1].toLong()
    private val digest = fields[2]

    // The optional component picker accepts either one original .tzst or the complete
    // pack-wine --addons ZIP. Skip only bounded, stored entries. Extract no ZIP paths.
    suspend fun importAddon(input: InputStream, dir: File, progress: (Long) -> Unit) {
        input.buffered().use { stream ->
            stream.mark(4)
            val zip = stream.read() == 0x50 && stream.read() == 0x4b
            stream.reset()
            if (!zip) return copy(stream, dir, progress)
            ZipInputStream(stream).use { archive ->
                val remaining = WineAddon.entries.mapNotNull { it.asset }.associateBy { it.name }.toMutableMap()
                var found = false
                while (true) {
                    currentCoroutineContext().ensureActive()
                    val entry = archive.nextEntry ?: break
                    val part = remaining.remove(entry.name)
                    require(part != null && entry.method == ZipEntry.STORED && entry.size == part.bytes) {
                        "请选择匹配的 wine-addons.zip 或 $name"
                    }
                    if (entry.name == name) {
                        copy(archive, dir, progress)
                        found = true
                    }
                    archive.closeEntry()
                }
                require(found) { "离线包缺少 $name" }
            }
        }
    }

    suspend fun copy(input: InputStream, dir: File, progress: (Long) -> Unit) {
        val sha = MessageDigest.getInstance("SHA-256")
        val buffer = ByteArray(128 * 1024)
        var total = 0L
        val file = File(dir, name)
        file.outputStream().use { out ->
            while (true) {
                currentCoroutineContext().ensureActive()
                val count = input.read(buffer)
                if (count < 0) break
                total += count
                require(total <= bytes) { "$name 超出预期大小" }
                sha.update(buffer, 0, count)
                out.write(buffer, 0, count)
                progress(total)
            }
        }
        val actual = sha.digest().joinToString("") { "%02x".format(it) }
        require(total == bytes && actual == digest) { "$name 校验失败，请重新下载或选择匹配的离线包" }
    }
}

internal class WineArchive(private val parts: List<WineAsset> = listOf(
    BuildConfig.WINLATOR_ROOT, BuildConfig.WINLATOR_PATCH, BuildConfig.WINLATOR_BOX,
    BuildConfig.WINLATOR_PREFIX,
).map(::WineAsset)) {
    // Never use names from a ZIP as output paths. Validate every compressed tar before extraction.
    suspend fun receive(dir: File, offline: InputStream?, progress: (Float) -> Unit): List<File> {
        var done = 0L
        val bytes = parts.sumOf { it.bytes }
        suspend fun copy(asset: WineAsset, input: InputStream) {
            asset.copy(input, dir) { progress((done + it).toFloat() / bytes) }
            done += asset.bytes
        }
        if (offline != null) {
            val pending = parts.associateBy { it.name }.toMutableMap()
            ZipInputStream(offline.buffered()).use { zip ->
                while (true) {
                    val entry = zip.nextEntry ?: break
                    val asset = requireNotNull(pending.remove(entry.name)) { "Wine 离线包包含未知或重复文件" }
                    copy(asset, zip)
                }
            }
            require(pending.isEmpty()) { "Wine 离线包缺少运行组件" }
        } else {
            for (part in parts) {
                val url = if (part.path.contains("/releases/download/")) {
                    "https://github.com/${part.path}"
                } else if (part.name == WineOffice.asset.name) {
                    "https://github.com/ttv20/wine4office/releases/download/${BuildConfig.WINE4OFFICE_TAG}/${part.name}"
                } else "https://raw.githubusercontent.com/brunodev85/winlator-app/" +
                    BuildConfig.WINLATOR_REV + "/app/src/main/assets/" + part.path
                val conn = URL(url).openConnection() as HttpsURLConnection
                try {
                    conn.connectTimeout = 20_000
                    conn.readTimeout = 60_000
                    check(conn.responseCode == 200) { "下载 Wine 失败（HTTP "+conn.responseCode+"）" }
                    conn.inputStream.use { copy(part, it) }
                } finally {
                    conn.disconnect()
                }
            }
        }
        return parts.map { File(dir, it.name) }
    }
}
