package dev.warpterminal.mobile

import android.system.Os
import com.github.luben.zstd.ZstdInputStream
import java.io.File
import java.io.InputStream
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

/** Separate WoW64 runner. Only dedicated prefixes get its /opt/wine bind. */
internal class WineOffice(private val base: File, private val root: File) {
    companion object {
        val asset = WineAsset(BuildConfig.WINE4OFFICE_PACKAGE)
        const val VERSION = "0.1.11 RC2"
    }
    val runner = File(base, "office-${BuildConfig.WINE4OFFICE_REV}")
    fun owns(container: File) = File(container, ".wine4office").isFile
    private fun valid(dir: File) = listOf("bin/wine", "bin/wineserver", "share/wine/wine.inf",
        "lib/wine/x86_64-unix/ntdll.so", "lib/wine/x86_64-unix/winex11.so",
        "lib/wine/x86_64-windows/ntdll.dll", "lib/wine/i386-windows/ntdll.dll").all { File(dir, it).length() > 0 }
    fun installed() = File(runner, ".ready").isFile && valid(runner)

    suspend fun install(source: (() -> InputStream)?, progress: (Float) -> Unit, probe: (File) -> Unit) {
        if (installed()) return
        val stage = File(base, "install-office")
        cleanWineTree(stage)
        check(stage.mkdirs())
        try {
            val archive = if (source != null) {
                source().use { stream -> asset.copy(stream, stage) { progress(it.toFloat() / asset.bytes) } }
                File(stage, asset.name)
            } else WineArchive(listOf(asset)).receive(stage, null, progress).single()
            archive.inputStream().buffered().use { extractLinuxTar(ZstdInputStream(it), stage) }
            val temp = File(stage, asset.name.removeSuffix(".tar.zst"))
            check(valid(temp)) { "Wine4Office 运行时不完整" }
            for (name in listOf("sourcehansans.ttc", "unifont.ttf")) {
                val link = File(temp, "share/wine/fonts/mt-$name")
                Os.symlink(File(root, "usr/share/wine/fonts/$name").relativeTo(File(runner, "share/wine/fonts")).path, link.path)
            }
            probe(temp)
            currentCoroutineContext().ensureActive()
            File(temp, ".ready").writeText(BuildConfig.WINE4OFFICE_REV)
            cleanWineTree(runner)
            Os.rename(temp.path, runner.path)
        } finally { cleanWineTree(stage) }
    }

    // The Winlator template disables wineboot updates. Populate the matching PE modules
    // explicitly before publishing a new prefix, leaving existing Windows installations alone.
    suspend fun initialize(container: File) {
        check(installed())
        val windows = File(container, "home/.wine/drive_c/windows")
        for ((arch, dir) in listOf("x86_64" to "system32", "i386" to "syswow64")) {
            // The template's common-controls v6 predates Wine's split comctl32_v6.dll.
            // An ABI mismatch here makes property sheets (including winecfg) exit silently.
            val processor = if (arch == "x86_64") "amd64" else "x86"
            val controls = File(windows, "winsxs").listFiles().orEmpty().single {
                it.name.startsWith("${processor}_microsoft.windows.common-controls_")
            }
            File(runner, "lib/wine/$arch-windows/comctl32_v6.dll").copyTo(File(controls, "comctl32.dll"), overwrite = true)
            for (module in checkNotNull(File(runner, "lib/wine/$arch-windows").listFiles())) {
                currentCoroutineContext().ensureActive()
                if (!module.isFile || module.extension == "a") continue
                module.copyTo(File(windows, "$dir/${module.name}"), overwrite = true)
                if (arch == "x86_64" && File(windows, module.name).isFile) {
                    module.copyTo(File(windows, module.name), overwrite = true)
                }
            }
        }
        File(container, "home/.wine/user.reg").appendText("""

            [Software\\Wine\\X11 Driver]
            "UseXVidMode"="N"

            [Software\\Wine\\Mono]
            "RuntimePath"="Z:\\usr\\share\\wine\\mono\\wine-mono-10.1.0"
        """.trimIndent() + "\n")
        File(container, ".wine4office").writeText(BuildConfig.WINE4OFFICE_REV)
    }
}
