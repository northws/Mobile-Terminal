package dev.warpterminal.mobile

import android.content.Context
import android.system.Os
import com.github.luben.zstd.ZstdInputStream
import java.io.File
import java.io.InputStream
import java.nio.file.Files
import java.security.MessageDigest
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

internal enum class WineAddon(val title: String, val description: String, val spec: String? = null) {
    LIBERATION("Liberation 2.1.5", "西文字体，含 Sans、Serif 和 Mono"),
    WENQUANYI("文泉驿微米黑", "中文界面与等宽文本"),
    WENQUANYIZENHEI("文泉驿正黑", "简繁中文及日、韩文字形"),
    VCRUN2005("Visual C++ 2005", "VC80 并行程序集", BuildConfig.WINLATOR_VCRUN2005),
    VCRUN2010("Visual C++ 2010", "VC100 运行库与 OpenMP", BuildConfig.WINLATOR_VCRUN2010),
    DIRECT3D("DirectX 辅助库", "D3DX 9–11 与 D3DCompiler", BuildConfig.WINLATOR_DIRECT3D),
    DIRECTPLAY("DirectPlay", "旧游戏联机功能 · 32 位", BuildConfig.WINLATOR_DIRECTPLAY),
    DIRECTSOUND("DirectSound", "音效与混音", BuildConfig.WINLATOR_DIRECTSOUND),
    DIRECTMUSIC("DirectMusic", "旧游戏音乐 · 32 位", BuildConfig.WINLATOR_DIRECTMUSIC),
    DIRECTSHOW("DirectShow", "视频播放与媒体过滤器", BuildConfig.WINLATOR_DIRECTSHOW),
    WMDECODER("Windows Media", "WMA / WMV 解码 · 32 位", BuildConfig.WINLATOR_WMDECODER),
    XAUDIO("XAudio 和 XACT", "XAudio 2、X3DAudio 与 XACT 引擎", BuildConfig.WINLATOR_XAUDIO);

    val verb get() = name.lowercase()
    val asset = spec?.let(::WineAsset)
}

// Wine's text registry escapes non-ASCII UTF-16 code units. Never replace existing user aliases.
internal fun wineFontRegistry(registry: String, aliases: List<String>): String {
    val key = """[Software\\Wine\\Fonts\\Replacements]"""
    var inKey = false
    val existing = mutableSetOf<String>()
    for (line in registry.lineSequence()) {
        if (line.startsWith('[')) inKey = line.startsWith(key, ignoreCase = true)
        if (inKey && line.startsWith('"')) existing.add(line.substringBefore('=').lowercase())
    }
    val extra = aliases.mapNotNull { row ->
        val alias = buildString {
            append('"')
            for (c in row.substringBefore('\t')) {
                if (c.code < 128) append(c) else append("\\x" + c.code.toString(16).padStart(4, '0'))
            }
            append('"')
        }
        if (existing.add(alias.lowercase())) "$alias=\"${row.substringAfter('\t')}\"" else null
    }
    return if (extra.isEmpty()) registry else registry + "\n$key\n" + extra.joinToString("\n", postfix = "\n")
}

internal class WineAddons(private val context: Context, private val base: File, root: File) {
    private val shared = File(root, "usr/share/wine")
    private val fonts = File(root, "opt/wine/share/wine/fonts")
    private val stage = File(base, "install-addons")
    private val defaults by lazy { bundled("defaults") }
    private fun bundled(name: String) = context.assets.open("generated/winetricks/$name.spec")
        .bufferedReader().use { it.readText().trim() }

    private suspend fun unpack(name: String, spec: String?, source: (() -> InputStream)?, progress: (Float) -> Unit): File {
        val dest = File(stage, "payload")
        check(dest.mkdirs()) { "无法创建扩展安装目录" }
        val asset = WineAsset(spec ?: bundled(name))
        if (source != null) {
            asset.importAddon(source(), stage) { progress(it.toFloat() / asset.bytes) }
        } else if (spec != null) {
            WineArchive(listOf(asset)).receive(stage, null, progress)
        } else {
            context.assets.open("generated/winetricks/${asset.name}").use { input ->
                asset.copy(input, stage) { progress(it.toFloat() / asset.bytes) }
            }
        }
        File(stage, asset.name).inputStream().buffered().use { extractLinuxTar(ZstdInputStream(it), dest) }
        currentCoroutineContext().ensureActive()
        return dest
    }

    private val core = listOf("fonts/sourcehansans.ttc", "fonts/unifont.ttf", "aliases.tsv") +
        listOf("x86", "x86_64").flatMap { arch -> listOf(
            "mono/wine-mono-10.1.0/bin/libmono-2.0-$arch.dll", "gecko/wine-gecko-2.47.4-$arch/xul.dll",
            "gecko/wine-gecko-2.47.4-$arch/VERSION") }
    private fun valid(dir: File) = core.all { File(dir, it).length() > 0 }
    private fun ready() = File(shared, ".version").let { it.isFile && it.readText() == defaults && valid(shared) }

    // Wine 10.10 looks here for both architectures. No MSI prompts or per-prefix copies.
    suspend fun ensureDefaults(progress: (Float) -> Unit) {
        val old = File(base, "previous-addons")
        cleanWineTree(stage)
        if (!shared.exists() && old.isDirectory) Os.rename(old.path, shared.path)
        if (!ready()) {
            try {
                val candidate = unpack("defaults", null, null, progress)
                check(valid(candidate)) { "Wine 默认扩展不完整" }
                File(candidate, ".version").writeText(defaults)
                cleanWineTree(old)
                shared.parentFile!!.mkdirs()
                if (shared.exists()) Os.rename(shared.path, old.path)
                try {
                    Os.rename(candidate.path, shared.path)
                } catch (e: Exception) {
                    if (old.exists()) Os.rename(old.path, shared.path)
                    throw e
                }
            } finally { cleanWineTree(stage) }
        }
        cleanWineTree(old)
        for (name in listOf("sourcehansans.ttc", "unifont.ttf")) {
            val link = File(fonts, "mt-$name")
            if (!link.exists()) {
                Files.deleteIfExists(link.toPath())
                Os.symlink(File(shared, "fonts/$name").relativeTo(fonts).path, link.path)
            }
        }
    }

    fun configureFonts(container: File, extraAliases: List<String> = emptyList()) {
        val reg = File(container, "home/.wine/user.reg")
        val before = reg.readText()
        val after = wineFontRegistry(before, File(shared, "aliases.tsv").readLines() + extraAliases)
        if (before != after) {
            val tmp = File(container, "font-registry.new")
            tmp.writeText(after)
            Os.rename(tmp.path, reg.path)
        }
    }

    fun installed(container: File) = WineAddon.entries.filterTo(mutableSetOf()) {
        File(container, "addons/${it.verb}/installed").isFile
    }

    private fun target(container: File, path: String): File {
        val windows = File(container.canonicalFile, "home/.wine/drive_c/windows")
        val file = File(windows, path)
        check(path.split('/').none { it in listOf("", ".", "..") } && file.canonicalFile == file &&
            path.substringBefore('/') in setOf("Fonts", "winsxs", "system32", "syswow64")) { "扩展安装路径无效" }
        return file
    }

    fun overrides(container: File) = installed(container).flatMap { addon ->
        File(container, "addons/${addon.verb}/files").readLines().mapNotNull { line ->
            val name = line.substringAfter('\t').substringAfterLast('/')
            if (name.endsWith(".dll")) name.removeSuffix(".dll") else null
        }
    }.distinct()

    // The manifest is committed before the first file is changed. A missing installed
    // marker means installation or removal was interrupted and must roll back on retry.
    fun recover(container: File) {
        for (addon in WineAddon.entries) {
            val dir = File(container, "addons/${addon.verb}")
            if (dir.exists() && !File(dir, "installed").exists()) restore(container, dir)
        }
    }

    private fun restore(container: File, dir: File) {
        val manifest = File(dir, "files")
        if (manifest.isFile) for (line in manifest.readLines()) {
            val path = line.substringAfter('\t')
            val file = target(container, path)
            val backup = File(dir, "original/$path")
            // Do not overwrite a replacement installed later by an application.
            if (file.exists() && digest(file) != line.substringBefore('\t')) continue
            if (backup.isFile) Os.rename(backup.path, file.path)
            else if (File(dir, "absent/$path").exists()) Files.deleteIfExists(file.toPath())
        }
        cleanWineTree(dir)
    }

    suspend fun change(container: File, addon: WineAddon, remove: Boolean, source: (() -> InputStream)?, progress: (Float) -> Unit) {
        recover(container)
        val dir = File(container, "addons/${addon.verb}")
        val marker = File(dir, "installed")
        if (remove) {
            Files.deleteIfExists(marker.toPath())
            restore(container, dir)
            return
        }
        if (marker.exists()) return
        cleanWineTree(stage)
        try {
            val payload = unpack(addon.verb, addon.spec, source, progress)
            val files = payload.walkTopDown().filter { it.isFile }.toList()
            check(files.isNotEmpty()) { "扩展没有可安装的文件" }
            check(dir.mkdirs())
            val manifest = File(stage, "files")
            manifest.bufferedWriter().use { out ->
                for (file in files) {
                    currentCoroutineContext().ensureActive()
                    val path = file.relativeTo(payload).path
                    val dest = target(container, path)
                    if (dest.exists()) dest.copyTo(File(dir, "original/$path"))
                    else File(dir, "absent/$path").apply { parentFile!!.mkdirs(); createNewFile() }
                    out.appendLine("${digest(file)}\t$path")
                }
            }
            Os.rename(manifest.path, File(dir, "files").path)
            for (file in files) {
                currentCoroutineContext().ensureActive()
                val dest = target(container, file.relativeTo(payload).path)
                dest.parentFile!!.mkdirs()
                Os.rename(file.path, dest.path)
            }
            check(marker.createNewFile())
        } finally {
            if (!marker.exists()) restore(container, dir)
            cleanWineTree(stage)
        }
    }

    private fun digest(file: File): String {
        val sha = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buffer = ByteArray(65536)
            while (true) {
                val count = input.read(buffer)
                if (count < 0) break
                sha.update(buffer, 0, count)
            }
        }
        return sha.digest().joinToString("") { "%02x".format(it) }
    }
}

// Do not follow dosdevices or Winlator's root alias when discarding a staging tree.
internal fun cleanWineTree(dir: File) {
    if (dir.exists()) Files.walk(dir.toPath()).use { paths ->
        paths.sorted(Comparator.reverseOrder()).forEach(Files::delete)
    }
}
