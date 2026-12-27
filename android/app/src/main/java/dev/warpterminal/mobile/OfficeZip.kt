package dev.warpterminal.mobile

import java.io.File
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.util.UUID
import java.util.zip.ZipInputStream
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

// Stage outside D: so interrupted imports cannot be mistaken for deployable media.
internal object OfficeZip {
    private val allowed = Regex("setup[.]exe|Data/(?:v64(?:_[0-9.]+)?[.]cab|[0-9.]+/[a-z0-9_.-]+[.](?:cab|dat|cat))", RegexOption.IGNORE_CASE)
    private val wrapper = Regex("^(Office/){1,2}", RegexOption.IGNORE_CASE)
    private const val mib = 1024L * 1024

    suspend fun import(home: File, input: InputStream, progress: (Long) -> Unit): String {
        val stage = File(home.parentFile, "office-zip.tmp")
        cleanWineTree(stage)
        val root = File(stage, "Downloads/Office")
        check(root.mkdirs())
        try {
            val context = currentCoroutineContext()
            val seen = mutableSetOf<String>()
            var total = 0L
            val budget = minOf(16 * 1024 * mib, stage.usableSpace - 512 * mib)
            ZipInputStream(input.buffered(256 * 1024)).use { zip ->
                val buffer = ByteArray(256 * 1024)
                var count = 0
                while (true) {
                    context.ensureActive()
                    val entry = zip.nextEntry ?: break
                    val path = entry.name.replace('\\', '/').trimEnd('/')
                    require(++count <= 4096 && path.length <= 512 && path.split('/').none { it.isEmpty() || it == "." || it == ".." }) { "Office ZIP 文件路径无效" }
                    val relative = path.replace(wrapper, "")
                    val target = if (!entry.isDirectory && allowed.matches(relative)) {
                        require(seen.add(relative.lowercase())) { "ZIP 内包含重复的 Office 文件" }
                        File(root, relative).apply { parentFile!!.mkdirs() }
                    } else null
                    target?.outputStream().use { out ->
                        while (true) {
                            context.ensureActive()
                            val n = zip.read(buffer)
                            if (n < 0) break
                            total += n
                            check(total <= budget) { "ZIP 解压超过 16 GiB 或存储空间不足" }
                            out?.write(buffer, 0, n)
                            if (total / (16 * mib) != (total - n) / (16 * mib)) progress(total / mib)
                        }
                    }
                }
            }
            val media = OfficeMedia.find(stage).firstOrNull() ?: error("请选择含 setup.exe 和完整 64 位 Office/Data 的离线 ZIP，单独的 EXE 无法离线部署")
            val matches = home.listFiles().orEmpty().filter { it.name.equals("Downloads", true) }
            check(matches.size <= 1) { "D 盘存在多个同名 Downloads 目录，请先整理" }
            val downloads = matches.singleOrNull() ?: File(home, "Downloads")
            check(!Files.isSymbolicLink(home.toPath()) && !Files.isSymbolicLink(downloads.toPath())) { "无法使用链接目录导入 Office" }
            check(downloads.isDirectory || downloads.mkdirs()) { "无法创建 D 盘下载目录" }
            context.ensureActive()
            Files.move(root.parentFile!!.toPath(), File(downloads, "Office-ZIP-${UUID.randomUUID()}").toPath(), ATOMIC_MOVE)
            return media.version
        } finally { cleanWineTree(stage) }
    }
}
