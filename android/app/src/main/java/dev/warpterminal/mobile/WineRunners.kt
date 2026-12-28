package dev.warpterminal.mobile

import android.system.Os
import java.io.File
import java.io.InputStream
import java.nio.file.Files
import java.util.zip.GZIPInputStream
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import org.tukaani.xz.XZInputStream

internal enum class WineRunner(val label: String, spec: String? = null, val signature: String = "") {
    WINE_1123("Wine 11.23", BuildConfig.WINE_RUNNER_WINE, "wine-11.23"),
    WINLATOR("Winlator Wine 10.10"),
    PROTON_1103("Proton 11.0-3", BuildConfig.WINE_RUNNER_PROTON, "wine-11.0"),
    GE_1120("GE-Proton 11-20", BuildConfig.WINE_RUNNER_GE, "wine-11.0"),
    CACHY_1204("Proton-CachyOS 11.0 · 20261204", BuildConfig.WINE_RUNNER_CACHY, "wine-11.0"),
    OFFICE("Wine4Office 11.14");

    val asset = spec?.let(::WineAsset)
    val customProton get() = this == GE_1120 || this == CACHY_1204
    val proton get() = this == PROTON_1103 || customProton
    val directory get() = checkNotNull(asset).name.substringBeforeLast(".tar.") +
        if (customProton) "/files" else ""
}

internal class WineRunners(private val base: File, private val root: File, private val office: WineOffice) {
    private val downloads = File(base, "runners")
    fun directory(version: WineRunner) = when (version) {
        WineRunner.WINLATOR -> File(root, "opt/wine")
        WineRunner.OFFICE -> office.runner
        else -> File(downloads, version.name)
    }

    fun current(container: File): WineRunner {
        val marker = File(container, ".runner")
        return when {
            marker.isFile -> {
                val name = runCatching { marker.readText().trim() }.getOrNull()
                WineRunner.entries.firstOrNull { it.name == name }
                    ?: error("无法识别容器的 Wine 版本，请从快照恢复")
            }
            office.owns(container) -> WineRunner.OFFICE
            else -> WineRunner.WINLATOR
        }
    }

    private fun valid(dir: File) = listOf("bin/wine", "bin/wineserver", "share/wine/wine.inf",
        "lib/wine/x86_64-unix/ntdll.so", "lib/wine/x86_64-unix/winex11.so",
        "lib/wine/i386-windows/ntdll.dll", "lib/wine/x86_64-windows/ntdll.dll").all { File(dir, it).length() > 0 }

    fun installed(version: WineRunner) = when (version) {
        WineRunner.WINLATOR -> File(root, ".ready").isFile
        WineRunner.OFFICE -> office.installed()
        else -> directory(version).let { File(it, ".ready").isFile && valid(it) }
    }

    fun wayland(version: WineRunner) = version == WineRunner.WINLATOR || listOf(
        "x86_64-unix/winewayland.so", "x86_64-windows/winewayland.drv", "i386-windows/winewayland.drv"
    ).all { File(directory(version), "lib/wine/$it").isFile }

    suspend fun install(version: WineRunner, source: (() -> InputStream)?, progress: (Float) -> Unit,
        probe: (File) -> Unit) {
        if (installed(version)) return
        val asset = requireNotNull(version.asset) { "请先安装 ${version.label}" }
        val stage = File(downloads, ".install")
        cleanWineTree(stage)
        check(stage.mkdirs()) { "无法创建运行时安装目录" }
        try {
            val archive = if (source != null) {
                source().use { input -> asset.copy(input, stage) { progress(it.toFloat() / asset.bytes) } }
                File(stage, asset.name)
            } else WineArchive(listOf(asset)).receive(stage, null, progress).single()
            archive.inputStream().buffered(128 * 1024).use { stream ->
                val tar = if (asset.name.endsWith(".tar.gz")) GZIPInputStream(stream, 65536)
                    else XZInputStream(stream, 128 * 1024)
                extractLinuxTar(tar, stage)
            }
            val candidate = File(stage, version.directory)
            check(valid(candidate)) { "归档缺少 Wine x86_64 或 WoW64 组件" }
            val target = directory(version)
            for (name in listOf("sourcehansans.ttc", "unifont.ttf")) {
                val link = "share/wine/fonts/mt-$name"
                File(candidate, link).parentFile!!.mkdirs()
                Os.symlink(File(root, "usr/share/wine/fonts/$name").relativeTo(File(target, link).parentFile!!).path,
                    File(candidate, link).path)
            }
            probe(candidate)
            currentCoroutineContext().ensureActive()
            File(candidate, ".ready").writeText(asset.name)
            cleanWineTree(target)
            Os.rename(candidate.path, target.path)
        } finally { cleanWineTree(stage) }
    }

    // Wine places this marker after the DOS header. Never replace a user's native DLL.
    private fun builtin(file: File): Boolean {
        if (!file.isFile || Files.isSymbolicLink(file.toPath())) return false
        return file.inputStream().use { stream ->
            val header = ByteArray(80)
            stream.read(header) == header.size && String(header, 64, 16, Charsets.US_ASCII) == "Wine builtin DLL"
        }
    }

    // Only modify a private staging copy. Replace both the 32/64-bit PE files and
    // common controls. Refresh hidden originals under DXVK, XInput and Winetricks.
    suspend fun populate(container: File, version: WineRunner) {
        check(installed(version)) { "请先安装 ${version.label}" }
        val dir = directory(version)
        val local = container.canonicalFile
        val windows = File(local, "home/.wine/drive_c/windows")
        val backups = File(local, "addons").listFiles().orEmpty().map { File(it, "original") }
        val job = currentCoroutineContext()
        fun update(from: File, dest: File) {
            if (Files.isSymbolicLink(dest.toPath()) || (dest.exists() && !builtin(dest))) return
            check(dest.canonicalFile == dest) { "容器的系统目录链接无效" }
            from.copyTo(dest, overwrite = true)
        }
        for ((arch, target) in listOf("x86_64" to "system32", "i386" to "syswow64")) {
            val modules = File(dir, "lib/wine/$arch-windows")
            val cpu = if (arch == "x86_64") "amd64" else "x86"
            val controls = File(modules, "comctl32_v6.dll").takeIf { it.isFile } ?: File(modules, "comctl32.dll")
            for (sxs in File(windows, "winsxs").listFiles().orEmpty()) {
                if (sxs.name.startsWith("${cpu}_microsoft.windows.common-controls_") && sxs.isDirectory)
                    update(controls, File(sxs, "comctl32.dll"))
            }
            for (file in checkNotNull(modules.listFiles())) {
                job.ensureActive()
                if (!file.isFile || file.extension == "a") continue
                val path = "$target/${file.name}"
                val original = File(local, "original/$path")
                val addon = backups.map { File(it, path) }.firstOrNull { it.isFile }
                update(file, addon ?: original.takeIf { it.isFile } ?: File(windows, path))
                if (arch == "x86_64" && File(windows, file.name).isFile) update(file, File(windows, file.name))
            }
        }
        val marker = File(local, ".runner")
        check(!Files.isSymbolicLink(marker.toPath()))
        marker.writeText(version.name)
    }
}
