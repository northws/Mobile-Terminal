package dev.warpterminal.mobile

import android.content.Context
import android.net.Uri
import android.system.Os
import com.github.luben.zstd.ZstdInputStream
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.nio.file.Files
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext

internal class WineRuntime(
    private val context: Context,
    private val base: File = File(context.filesDir, "wine"),
) : RuntimeEnvironment {
    private val revision = BuildConfig.WINLATOR_REV
    private val root = File(base, revision)
    private val loader = File(context.applicationInfo.nativeLibraryDir, "libtawcroot.so")
    private val containers = File(base, "containers")
    private val prepare = Mutex()
    override val home get() = File(base, "exchange")
    override fun installed() = File(root, ".ready").isFile && File(root, "usr/local/bin/box64").canExecute() &&
        File(root, "opt/wine/bin/wine").isFile && File(root, "home/xuser/.wine/user.reg").isFile

    override suspend fun install(progress: (String, Float?) -> Unit) = installFrom(null, progress)

    suspend fun installFrom(source: Uri?, progress: (String, Float?) -> Unit) = withContext(Dispatchers.IO) {
        installArchive(source?.let { uri -> { context.contentResolver.openInputStream(uri) ?: throw IOException("无法读取离线包") } }, progress)
    }

    internal suspend fun installArchive(offline: (() -> InputStream)?, progress: (String, Float?) -> Unit) = prepare.withLock {
        if (installed()) return@withLock
        check(loader.canExecute()) { "安装包缺少 ARM64 加载器" }
        base.mkdirs()
        val staging = File(base, "installing")
        clean(staging)
        val candidate = File(staging, "root")
        check(candidate.mkdirs()) { "无法准备 Wine 安装目录" }
        try {
            val parts = WineArchive().receive(staging, offline?.invoke()) {
                progress(if (offline == null) "正在下载并校验 Wine" else "正在校验 Wine 离线包", it)
            }
            progress("正在准备 Wine 和 Box64", null)
            val template = File(candidate, "home/xuser")
            for ((i, part) in parts.withIndex()) {
                val dir = if (i == 3) template else candidate
                dir.mkdirs()
                part.inputStream().buffered().use { extractLinuxTar(ZstdInputStream(it), dir) }
            }
            // Winlator glibc and libxcb use this absolute path inside the guest. The link
            // never resolves to another Android application's data directory.
            val alias = File(candidate, "data/data/com.winlator/files")
            alias.mkdirs()
            Os.symlink("../../../..", File(alias, "rootfs").path)
            for (dir in listOf("proc", "dev", "sys", "tmp/shm", "tmp/.X11-unix", "mnt/exchange")) File(candidate, dir).mkdirs()
            Os.chmod(File(candidate, "usr/local/bin/box64").path, 493)
            context.assets.open("generated/wine-pe.so").use { input ->
                File(candidate, "usr/lib/mt-pe.so").outputStream().use { input.copyTo(it) }
            }
            val windows = File(template, ".wine/drive_c/windows")
            for ((arch, target) in listOf("x86_64" to "system32", "i386" to "syswow64")) {
                val from = File(candidate, "opt/wine/lib/wine/$arch-windows")
                val to = File(windows, target)
                to.mkdirs()
                for (dll in checkNotNull(from.listFiles())) {
                    currentCoroutineContext().ensureActive()
                    val dest = File(to, dll.name)
                    if (!dest.exists()) dll.copyTo(dest)
                }
            }
            File(candidate, "system/fonts").mkdirs()
            home.mkdirs()
            progress("正在验证 Wine 加载器", null)
            val check = command(candidate, null, listOf("--version")).start()
            try {
                check(check.waitFor(40, TimeUnit.SECONDS) && check.exitValue() == 0 &&
                    check.inputStream.bufferedReader().use { it.readText() }.contains("wine-10.10")) { "Wine 加载器自检失败" }
            } finally { if (check.isAlive) check.destroyForcibly() }
            currentCoroutineContext().ensureActive()
            File(candidate, ".ready").writeText(revision)
            clean(root)
            Os.rename(candidate.path, root.path)
        } finally { clean(staging) }
    }

    // Files.walk never follows the Winlator root alias or dosdevices symlinks.
    private fun clean(dir: File) {
        if (dir.exists()) Files.walk(dir.toPath()).use { paths ->
            paths.sorted(Comparator.reverseOrder()).forEach(Files::delete)
        }
    }

    suspend fun container(id: Int): File = prepare.withLock {
        require(id > 0)
        check(installed()) { "Wine 未安装" }
        val path = File(containers, id.toString())
        if (path.isDirectory) return@withLock path
        val temp = File(containers, "$id.new")
        clean(temp)
        val user = File(temp, "home")
        val prefix = File(user, ".wine")
        val template = File(root, "home/xuser/.wine")
        for (dir in listOf("tmp/shm", "tmp/.X11-unix", "home/.wine/dosdevices")) File(temp, dir).mkdirs()
        val job = currentCoroutineContext()
        Files.walk(template.toPath()).use { paths ->
            paths.forEach { src ->
                job.ensureActive()
                if (!Files.isSymbolicLink(src)) {
                    val dest = File(prefix, src.toFile().relativeTo(template).path)
                    if (src.toFile().isDirectory) dest.mkdirs() else src.toFile().copyTo(dest)
                }
            }
        }
        // Inside a tawcroot bind the kernel resolves dosdevices links against
        // the backing directory. Absolute guest paths would target Android.
        val drives = File(prefix, "dosdevices")
        for ((drive, dest) in mapOf("c:" to File(prefix, "drive_c"), "d:" to home, "z:" to root)) {
            Os.symlink(dest.relativeTo(drives).path, File(drives, drive).path)
        }
        // TAWC places each X11 host at (0, 0). Keep Wine's non-client frame
        // inside that host so Wine does not wait for an impossible decoration offset.
        File(prefix, "user.reg").appendText("""

            [Software\\Wine\\X11 Driver]
            "Decorated"="N"
            "Managed"="Y"
            "GrabFullscreen"="N"

            [Software\\Wine\\Explorer]
            "ShowSystray"=dword:00000000
            "EnableShell"=dword:00000000
        """.trimIndent() + "\n")
        File(root, "opt/apps/7-Zip").copyRecursively(File(prefix, "drive_c/7-Zip"))
        Os.rename(temp.path, path.path)
        path
    }

    // Each tawcroot process holds a descriptor for each bind. Match our private home
    // by its inode, including when Wine starts a new Unix process for another window.
    fun windowOwner(pid: Int): Int? {
        if (pid <= 0) return null
        val fds = File("/proc/$pid/fd").listFiles() ?: return null
        for (fd in fds) {
            val link = runCatching { Os.readlink(fd.path) }.getOrNull() ?: continue
            if (!link.endsWith("/home")) continue
            val id = File(link).parentFile?.name?.toIntOrNull() ?: continue
            if (id > 0 && runCatching { Files.isSameFile(fd.toPath(), File(containers, "$id/home").toPath()) }.getOrDefault(false)) return id
        }
        return null
    }

    // An implicit Wine desktop is terminated by the Winlator build after startup.
    // Starting Explorer explicitly keeps its InputOnly clip window alive. Without
    // a desktop size, Wine still maps each top-level window separately.
    fun launch(container: File, args: List<String>): Process =
        run(container, listOf("C:\\windows\\system32\\explorer.exe", "/desktop") + args)

    fun run(container: File, args: List<String>, server: Boolean = false, diagnostic: File? = null): Process {
        val builder = command(root, container, args, server)
        return builder.redirectOutput(diagnostic ?: File("/dev/null")).start()
    }

    private fun command(fs: File, container: File?, args: List<String>, server: Boolean = false): ProcessBuilder {
        val cmd = mutableListOf(loader.path, "-s", "-r", fs.path)
        fun bind(from: String, to: String) { cmd.addAll(listOf("-b", "$from:$to")) }
        for (path in listOf("/dev", "/proc", "/sys")) bind(path, path)
        if (container != null) {
            bind(File(container, "home").path, "/home/xuser")
            bind(File(container, "tmp").path, "/tmp")
            bind(File(context.applicationInfo.dataDir, "share/xtmp/.X11-unix").path, "/tmp/.X11-unix")
            // Give tawcroot a guest path for reverse lookup of open D: descriptors.
            bind(home.path, "/mnt/exchange")
            if (File("/system/fonts").isDirectory) bind("/system/fonts", "/system/fonts:ro")
        }
        cmd.addAll(listOf("--", "/usr/local/bin/box64", if (server) "/opt/wine/bin/wineserver" else "/opt/wine/bin/wine"))
        cmd.addAll(args)
        return ProcessBuilder(cmd).directory(File(container ?: fs, "tmp")).redirectErrorStream(true).apply {
            environment().clear()
            environment().putAll(mapOf(
                "HOME" to "/home/xuser", "USER" to "xuser", "LANG" to "C.UTF-8", "TMPDIR" to "/tmp",
                "WINEPREFIX" to "/home/xuser/.wine", "PATH" to "/opt/wine/bin:/usr/local/bin:/usr/bin",
                "LD_LIBRARY_PATH" to "/usr/lib", "LD_PRELOAD" to "/usr/lib/mt-pe.so",
                "BOX64_LD_LIBRARY_PATH" to "/lib/x86_64-linux-gnu", "BOX64_LOG" to "0", "BOX64_NOBANNER" to "1",
                // The Winlator libc expects a SysV SHM broker address. TAWC does not provide
                // that broker. A missing socket lets Wine use ordinary X11 image transfer.
                "ANDROID_SYSVSHM_SERVER" to "/tmp/.sysvshm", "BOX64_DYNACACHE" to "0", "BOX64_DYNAREC_NOHOSTEXT" to "lrcpc2",
                "WINEDLLOVERRIDES" to "mscoree,mshtml,winemenubuilder.exe=", "WINEDEBUG" to "-all", "DISPLAY" to ":0",
            ))
        }
    }
}
