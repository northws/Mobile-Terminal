package dev.warpterminal.mobile

import android.content.SharedPreferences
import java.io.File
import java.nio.file.Files

/** Container numbers are permanent. Older installations stored only the highest number. */
internal data class WineContainers(val last: Int, val ids: List<Int>, val selected: Int) {
    fun add() = WineContainers(last + 1, ids + (last + 1), last + 1)

    fun remove(id: Int): WineContainers {
        require(id in ids)
        val left = ids - id
        if (left.isEmpty()) return WineContainers(last + 1, listOf(last + 1), last + 1)
        return copy(ids = left, selected = if (selected == id) left.firstOrNull { it > id } ?: left.last() else selected)
    }

    fun write(editor: SharedPreferences.Editor): SharedPreferences.Editor = editor.putInt("count", last)
        .putInt("selected", selected).putStringSet("containers", ids.map { it.toString() }.toSet())

    companion object {
        fun load(prefs: SharedPreferences): WineContainers {
            val last = prefs.getInt("count", 1).coerceAtLeast(1)
            val ids = prefs.getStringSet("containers", null)?.map { it.toInt() }?.sorted() ?: (1..last).toList()
            return WineContainers(last, ids, prefs.getInt("selected", 1).takeIf { it in ids } ?: ids.first())
        }
    }
}

internal class WineLibrary(private val prefs: SharedPreferences) {
    fun programs(id: Int) = prefs.getStringSet("programs-$id", null).orEmpty().sorted()

    fun add(id: Int, program: String): Boolean {
        val current = programs(id)
        val path = wineShortcutPath(program)
        if (current.any { wineShortcutPath(it).equals(path, ignoreCase = true) }) return false
        prefs.edit().putStringSet("programs-$id", current.toSet() + program).apply()
        return true
    }

    fun remove(id: Int, program: String) {
        prefs.edit().putStringSet("programs-$id", programs(id).toSet() - program).apply()
    }

    fun hidden(id: Int) = prefs.getStringSet("hidden-$id", null).orEmpty()
    fun setHidden(id: Int, keys: Set<String>) = prefs.edit().putStringSet("hidden-$id", keys).apply()

    // Persist the new roster and cleanup intent together before touching any prefix files.
    fun retire(id: Int, remaining: WineContainers) {
        require(id !in remaining.ids && id in WineContainers.load(prefs).ids)
        val pending = prefs.getStringSet("deleting", null).orEmpty() + id.toString()
        check(remaining.write(prefs.edit()).remove("profile-$id").remove("programs-$id").remove("hidden-$id")
            .putStringSet("deleting", pending).commit()) { "无法保存容器列表，未清理文件" }
    }

    fun pending(): List<Int> {
        val live = WineContainers.load(prefs).ids
        return prefs.getStringSet("deleting", null).orEmpty().mapNotNull { it.toIntOrNull() }.filter { it > 0 && it !in live }
    }

    fun cleaned(id: Int) {
        prefs.edit().putStringSet("deleting", prefs.getStringSet("deleting", null).orEmpty() - id.toString()).apply()
    }
}

// File-picker imports from earlier builds store a basename in D:\Downloads.
internal fun wineShortcutPath(value: String) = if (value.getOrNull(1) == ':') value else "D:\\Downloads\\$value"

internal data class WinePath(val path: String, val file: File)
internal data class WineEntry(val name: String, val directory: Boolean)

internal class WineFiles(private val prefix: File, private val shared: File) {
    private fun valid(name: String) = name.isNotBlank() && !name.endsWith('.') && !name.endsWith(' ') &&
        name.none { it.isISOControl() || it in "\\/:*?\"<>|" } && name.toByteArray().size <= 255

    private fun resolve(input: String): WinePath {
        val path = input.trim().removeSurrounding("\"").replace('/', '\\')
        val drive = path.firstOrNull()?.uppercaseChar()
        require((drive == 'C' || drive == 'D') && path.startsWith(":\\", 1) && path.length <= 4096) {
            "请输入 C:\\ 或 D:\\ 开头的完整路径"
        }
        var file = if (drive == 'C') prefix else shared
        check(file.isDirectory && !Files.isSymbolicLink(file.toPath())) { "磁盘不可用，请先准备容器" }
        val names = mutableListOf<String>()
        for (part in path.drop(3).split('\\').filter { it.isNotEmpty() }) {
            require(valid(part)) { "路径包含无效的文件名" }
            val exact = File(file, part)
            file = if (exact.exists()) exact else file.listFiles()?.singleOrNull { it.name.equals(part, true) }
                ?: error("路径不存在，请检查文件名和目录")
            require(!Files.isSymbolicLink(file.toPath())) { "无法导入符号链接" }
            names += file.name
        }
        require(file.canonicalFile.toPath().startsWith((if (drive == 'C') prefix else shared).canonicalFile.toPath()))
        return WinePath("$drive:\\" + names.joinToString("\\"), file)
    }

    fun executable(input: String, allowMsi: Boolean = false): WinePath {
        val app = resolve(input)
        require(app.file.isFile && (app.path.endsWith(".exe", true) || (allowMsi && app.path.endsWith(".msi", true)))) {
            "请选择 EXE 文件"
        }
        return app
    }

    fun list(path: String): List<WineEntry> {
        val dir = resolve(path).file
        return (dir.listFiles() ?: error("无法读取目录")).mapNotNull {
            if (!valid(it.name) || Files.isSymbolicLink(it.toPath())) null
            else if (it.isDirectory) WineEntry(it.name, true)
            else if (it.name.endsWith(".exe", true) && it.isFile) WineEntry(it.name, false)
            else null
        }.sortedWith(compareBy({ !it.directory }, { it.name.lowercase() }))
    }
}
