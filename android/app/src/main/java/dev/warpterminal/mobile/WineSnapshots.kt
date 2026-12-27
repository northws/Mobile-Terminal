package dev.warpterminal.mobile

import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.nio.file.Files
import java.nio.file.LinkOption.NOFOLLOW_LINKS
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.security.MessageDigest
import java.util.UUID
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

internal data class WineState(val profile: WineProfile, val programs: List<String>)
internal data class WineSnapshot(val key: String, val name: String, val created: Long, val bytes: Long)
internal enum class SnapshotAction(val label: String) { CREATE("创建"), RESTORE("恢复"), DELETE("删除") }

/** All snapshots are private, local and scoped to one container. Keep temporary trees
 * outside the live prefix. Copy symlinks as links, including dosdevices/d: and z:. */
internal class WineSnapshots(
    private val base: File,
    private val attributes: (File, File) -> Map<String, ByteArray> = { _, _ -> emptyMap() },
) {
    private fun folder(id: Int) = File(base, "snapshots/$id").also { require(id > 0) }
    private fun directory(id: Int, key: String): File {
        require(UUID.fromString(key).toString() == key) { "快照编号无效" }
        return File(folder(id), key)
    }
    private fun live(id: Int) = File(base, "containers/$id").also { require(id > 0) }
    private fun metadata(dir: File) = File(dir, "snapshot")
    private fun read(dir: File) = DataInputStream(metadata(dir).inputStream().buffered()).use {
        val info = WineSnapshot(dir.name, it.readUTF(), it.readLong(), it.readLong())
        val hash = it.readUTF()
        val profile = WineProfile.decode(it.readUTF())
        val count = it.readInt().also { n -> require(n in 0..100000) }
        val state = WineState(profile, List(count) { _ -> it.readUTF() })
        Triple(info, hash, state)
    }
    fun list(id: Int) = folder(id).listFiles().orEmpty().filter { !it.name.startsWith('.') && metadata(it).isFile }
        .map { read(it).first }.sortedByDescending { it.created }

    private suspend fun copy(from: File, to: File): Pair<Long, String> {
        val job = currentCoroutineContext()
        val digest = MessageDigest.getInstance("SHA-256")
        val buffer = ByteArray(128 * 1024)
        var bytes = 0L
        fun mark(value: String) { digest.update(value.toByteArray()); digest.update(0) }
        fun visit(file: File, dest: File) {
            job.ensureActive()
            val path = file.toPath()
            mark(file.relativeTo(from).path)
            when {
                Files.isSymbolicLink(path) -> {
                    val target = Files.readSymbolicLink(path)
                    mark("link:$target")
                    Files.createSymbolicLink(dest.toPath(), target)
                }
                Files.isDirectory(path, NOFOLLOW_LINKS) -> {
                    mark("directory")
                    check(dest.mkdir()) { "无法创建快照目录，请检查可用空间" }
                    for (entry in checkNotNull(file.listFiles()).sortedBy { it.name }) {
                        if (file == from && entry.name in setOf("tmp", ".restore-state")) continue
                        visit(entry, File(dest, entry.name))
                    }
                }
                Files.isRegularFile(path, NOFOLLOW_LINKS) -> {
                    mark("file:${file.length()}")
                    file.inputStream().use { input -> dest.outputStream().use { output ->
                        while (true) {
                            job.ensureActive()
                            val n = input.read(buffer)
                            if (n == -1) break
                            output.write(buffer, 0, n)
                            digest.update(buffer, 0, n)
                            bytes += n
                        }
                    } }
                    if (file.canExecute()) dest.setExecutable(true, true)
                }
                else -> error("容器中存在不支持的文件类型")
            }
            // Wine reparse points can be zero-byte files. Losing their metadata
            // breaks Click-to-Run DLL resolution on both restore and runner switch.
            if (!Files.isSymbolicLink(path)) {
                for ((name, value) in attributes(file, dest).toSortedMap()) {
                    mark("xattr:$name:${value.size}")
                    digest.update(value)
                }
            }
        }
        visit(from, to)
        check(File(to, "home/.wine/user.reg").isFile && File(to, "home/.wine/drive_c").isDirectory) { "快照前缀不完整" }
        return bytes to digest.digest().joinToString("") { "%02x".format(it) }
    }

    suspend fun create(id: Int, name: String, state: WineState): WineSnapshot {
        val title = name.trim()
        require(title.length in 1..64) { "请输入 1 至 64 个字符的快照名称" }
        val parent = folder(id)
        val temp = File(parent, ".new")
        cleanWineTree(temp)
        check(temp.mkdirs())
        try {
            val (bytes, hash) = copy(live(id), File(temp, "data"))
            val info = WineSnapshot(UUID.randomUUID().toString(), title, System.currentTimeMillis(), bytes)
            DataOutputStream(metadata(temp).outputStream().buffered()).use {
                it.writeUTF(title)
                it.writeLong(info.created)
                it.writeLong(bytes)
                it.writeUTF(hash)
                it.writeUTF(state.profile.encode())
                it.writeInt(state.programs.size)
                state.programs.forEach(it::writeUTF)
            }
            currentCoroutineContext().ensureActive()
            Files.move(temp.toPath(), directory(id, info.key).toPath(), ATOMIC_MOVE)
            return info
        } finally { cleanWineTree(temp) }
    }

    // If the app stopped between the two renames, the original prefix wins. Once the
    // new one is visible, replay its settings until SharedPreferences commits them.
    fun recover(id: Int, apply: (WineState) -> Unit) {
        val target = live(id)
        val old = File(target.parentFile, "$id.previous")
        if (!target.exists() && old.exists()) Files.move(old.toPath(), target.toPath(), ATOMIC_MOVE)
        val marker = File(target, ".restore-state")
        if (marker.isFile) {
            apply(read(directory(id, marker.readText())).third)
            Files.delete(marker.toPath())
        }
        cleanWineTree(old)
        cleanWineTree(File(target.parentFile, "$id.restoring"))
        cleanWineTree(File(folder(id), ".new"))
        cleanWineTree(File(folder(id), ".trash"))
    }

    suspend fun switchRunner(id: Int, current: WineState, modify: suspend (File) -> Unit) {
        val target = live(id)
        val stage = File(target.parentFile, "$id.restoring")
        val old = File(target.parentFile, "$id.previous")
        check(!old.exists() && !File(target, ".restore-state").exists()) { "请先完成上次恢复" }
        cleanWineTree(stage)
        try {
            val saved = create(id, "切换 Wine 前自动备份", current)
            check(target.usableSpace > saved.bytes) { "可用空间不足以复制当前容器" }
            copy(target, stage)
            for (name in listOf("tmp/shm", "tmp/.X11-unix")) check(File(stage, name).mkdirs())
            modify(stage)
            currentCoroutineContext().ensureActive()
            Files.move(target.toPath(), old.toPath(), ATOMIC_MOVE)
            try {
                Files.move(stage.toPath(), target.toPath(), ATOMIC_MOVE)
            } finally { recover(id) { error("意外的快照恢复标记") } }
        } finally { cleanWineTree(stage) }
    }

    suspend fun restore(id: Int, key: String, current: WineState, apply: (WineState) -> Unit) {
        val dir = directory(id, key)
        val (info, hash) = read(dir)
        val target = live(id)
        val stage = File(target.parentFile, "$id.restoring")
        val old = File(target.parentFile, "$id.previous")
        check(!old.exists() && !File(target, ".restore-state").exists()) { "请先完成上次恢复" }
        cleanWineTree(stage)
        try {
            check(copy(File(dir, "data"), stage) == (info.bytes to hash)) { "快照校验失败，当前容器已保留" }
            check(File(stage, ".wine4office").exists() == File(target, ".wine4office").exists()) { "快照运行时不匹配" }
            for (name in listOf("tmp/shm", "tmp/.X11-unix")) check(File(stage, name).mkdirs())
            File(stage, ".restore-state").writeText(key)
            create(id, "恢复前自动备份", current)
            currentCoroutineContext().ensureActive()
            Files.move(target.toPath(), old.toPath(), ATOMIC_MOVE)
            try {
                Files.move(stage.toPath(), target.toPath(), ATOMIC_MOVE)
            } finally { recover(id, apply) }
        } finally { cleanWineTree(stage) }
    }

    fun delete(id: Int, key: String) {
        val dir = directory(id, key)
        check(metadata(dir).isFile && !File(live(id), ".restore-state").exists()) { "无法删除该快照" }
        val trash = File(folder(id), ".trash")
        cleanWineTree(trash)
        Files.move(dir.toPath(), trash.toPath(), ATOMIC_MOVE)
        cleanWineTree(trash)
    }
}
