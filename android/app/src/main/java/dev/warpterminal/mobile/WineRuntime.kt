package dev.warpterminal.mobile

import android.content.Context
import android.net.Uri
import android.system.Os
import android.system.OsConstants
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
    // Wine crypt32 reads Android's system roots from /etc/security/cacerts.
    // Android 14+ may deliver newer roots through the Conscrypt APEX.
    private val systemRoots by lazy {
        listOf(File("/apex/com.android.conscrypt/cacerts"), File("/system/etc/security/cacerts"))
            .firstOrNull { it.isDirectory && it.canRead() && !it.list().isNullOrEmpty() }
    }
    private val loader = File(context.applicationInfo.nativeLibraryDir, "libtawcroot.so")
    private val containers = File(base, "containers")
    private val prepare = Mutex()
    private val prepareOffice = Mutex()
    val snapshots = WineSnapshots(base) { from, to ->
        Os.listxattr(from.path).filter { it.startsWith("user.WINE") }.associateWith { name ->
            Os.getxattr(from.path, name).also { Os.setxattr(to.path, name, it, 0) }
        }
    }
    val office = WineOffice(base, root)
    val drivers = WineDrivers(base)
    val freedrenoAvailable by lazy {
        val node = File("/dev/dri/renderD128")
        node.canRead() && node.canWrite() && runCatching {
            File("/sys/class/drm/renderD128/device/driver").canonicalFile.name in setOf("msm", "msm_drm")
        }.getOrDefault(false)
    }
    val runners = WineRunners(base, root, office)
    private val runnerInstall = Mutex()
    fun hasPrefix(id: Int) = File(containers, id.toString()).isDirectory
    fun runnerFor(id: Int): WineRunner? = File(containers, id.toString()).takeIf { it.isDirectory }?.let(runners::current)
    private val addons = WineAddons(context, base, root)
    private val dllOverrides = java.util.concurrent.ConcurrentHashMap<File, List<String>>()
    private val tools = File(base, "tools")
    private val gpu = File(base, "gpu-$revision")
    private val profiles = java.util.concurrent.ConcurrentHashMap<File, WineProfile>()
    private val toolsStamp by lazy { context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime.toString() }
    fun gpuInstalled() = File(gpu, "turnip.json").isFile &&
        listOf("system32", "syswow64").all { arch -> WineProfile(renderer = WineRenderer.VKD3D).dlls.all { File(gpu, "$arch/$it.dll").isFile } }

    suspend fun installGpu(source: Uri?, progress: (Float) -> Unit) = withContext(Dispatchers.IO) {
        installGpuArchive(source?.let { uri -> { context.contentResolver.openInputStream(uri) ?: throw IOException("无法读取 GPU 离线包") } }, progress)
    }

    suspend fun installGpuArchive(offline: (() -> InputStream)?, progress: (Float) -> Unit) = prepare.withLock {
        if (gpuInstalled()) return@withLock
        val stage = File(base, "install-gpu")
        cleanWineTree(stage)
        val temp = File(stage, "gpu")
        check(temp.mkdirs())
        try {
            val archive = WineArchive(listOf(BuildConfig.WINLATOR_DXVK, BuildConfig.WINLATOR_VKD3D).map(::WineAsset))
            for (part in archive.receive(stage, offline?.invoke(), progress)) {
                part.inputStream().buffered().use { extractLinuxTar(ZstdInputStream(it), temp) }
            }
            File(temp, "turnip.json").writeText("""{"file_format_version":"1.0.0","ICD":{"library_path":"/opt/mt-tools/lib/libvulkan_freedreno.so","api_version":"1.4.363"}}""")
            currentCoroutineContext().ensureActive()
            cleanWineTree(gpu)
            Os.rename(temp.path, gpu.path)
        } finally { cleanWineTree(stage) }
    }

    private fun replaceFile(from: File, dest: File) {
        val tmp = File(dest.parentFile, ".mt-${dest.name}.new")
        from.copyTo(tmp, overwrite = true)
        Os.rename(tmp.path, dest.path)
    }

    // Upgrade only our own driver files. Leave user prefixes and custom DLLs intact.
    private suspend fun prepareTools() {
        File(root, "exchange").mkdirs()
        File(root, "etc/security/cacerts").mkdirs()
        val marker = File(tools, ".version")
        val unix = File(root, "opt/wine/lib/wine/x86_64-unix/winewayland.so")
        for (type in WineDriver.entries) File(root, type.mount.removePrefix("/")).mkdirs()
        if (marker.isFile && marker.readText() == toolsStamp && unix.isFile) return
        val temp = File(base, "tools.new")
        cleanWineTree(temp)
        check(temp.mkdirs())
        context.assets.open("generated/wine-tools.tar").use { extractLinuxTar(it, temp) }
        File(temp, "mt-box64rc").writeText(WineBoxPreset.serviceDefaults)
        replaceFile(File(temp, "winewayland.so"), unix)
        replaceFile(File(temp, "winevulkan.so"), File(unix.parentFile, "winevulkan.so"))
        replaceFile(File(temp, "winex11.so"), File(unix.parentFile, "winex11.so"))
        for ((arch, dir) in listOf("x86_64" to "system32", "i386" to "syswow64")) {
            replaceFile(File(temp, "$dir/winewayland.drv"), File(root, "opt/wine/lib/wine/$arch-windows/winewayland.drv"))
        }
        for (name in listOf("opt/mt-tools", "opt/mt-gpu", "usr/share/warp-display", "usr/share/X11/xkb")) File(root, name).mkdirs()
        cleanWineTree(tools)
        Os.rename(temp.path, tools.path)
        marker.writeText(toolsStamp)
    }

    // Keep Unix modules tied to the runner ABI. Update files atomically so active siblings keep their mappings.
    private fun prepareRunner(version: WineRunner, dir: File) {
        val adapter = File(tools, "runners/${version.name}")
        if (!adapter.isDirectory) return
        val stamp = File(dir, ".mt-adapter")
        if (stamp.isFile && stamp.readText() == toolsStamp) return
        for (file in checkNotNull(adapter.listFiles())) {
            val path = when {
                file.name == "wineserver" -> "bin"
                version == WineRunner.OFFICE && file.name in setOf("d2d1.dll", "wined3d.dll", "user32.dll",
                    "kernelbase.dll", "crypt32.dll", "wintrust.dll") -> "lib/wine/x86_64-windows"
                else -> "lib/wine/x86_64-unix"
            }
            val dest = File(dir, "$path/${file.name}")
            check(dest.isFile) { "运行时缺少 ${file.name}" }
            replaceFile(file, dest)
            if (file.name == "wineserver") Os.chmod(dest.path, 493)
        }
        stamp.writeText(toolsStamp)
    }

    suspend fun configure(container: File, profile: WineProfile) = prepare.withLock {
        check(!profile.gpu || gpuInstalled()) { "请先安装 GPU 组件" }
        check(profile.gl != WineGl.FREEDRENO || freedrenoAvailable) { "设备不支持原生 Freedreno，请选择 Zink" }
        val version = runners.current(container)
        check(runners.installed(version)) { "请先安装 ${version.label}" }
        check(profile.display != WineDisplay.WAYLAND || runners.wayland(version)) { "当前运行时缺少 Wayland 驱动" }
        val dedicated = version != WineRunner.WINLATOR
        addons.ensureDefaults {}
        addons.recover(container)
        if (version == WineRunner.OFFICE && office.owns(container)) {
            if (!hasProcesses(container.name.toInt())) {
                WineOfficeRegistry.register(container)
                addons.configureFonts(container, WineOfficeRegistry.fallbackAliases)
            }
        } else addons.configureFonts(container)
        dllOverrides[container] = addons.overrides(container)
        prepareTools()
        prepareRunner(version, runners.directory(version))
        val windows = File(container, "home/.wine/drive_c/windows")
        replaceFile(File(tools, "mt-ime.exe"), File(windows, "mt-ime.exe"))
        val enabled = profile.dlls.toSet()
        val managed = WineProfile(renderer = WineRenderer.VKD3D, gamepad = true).dlls
        for (arch in listOf("system32", "syswow64")) {
            val dir = File(windows, arch)
            val original = File(container, "original/$arch").apply { mkdirs() }
            if (!dedicated) replaceFile(File(tools, "$arch/winewayland.drv"), File(dir, "winewayland.drv"))
            for (dll in managed) {
                val file = File(dir, "$dll.dll")
                val backup = File(original, file.name)
                // A backup exists until the atomic restore. Interrupted changes can be
                // retried per DLL, including after the user selects another profile.
                if (dll !in enabled) {
                    if (backup.isFile) Os.rename(backup.path, file.path)
                    continue
                }
                if (!backup.exists()) replaceFile(file, backup)
                val source = if (dll in WineProfile.pads) File(tools, "$arch/mt-xinput.dll")
                    else File(gpu, "$arch/$dll.dll")
                replaceFile(source, file)
            }
        }
        profiles[container] = profile
    }
    override val home get() = File(base, "exchange")
    override fun installed() = File(root, ".ready").isFile && File(root, "usr/local/bin/box64").canExecute() &&
        File(root, "opt/wine/bin/wine").isFile && File(root, "home/xuser/.wine/user.reg").isFile

    override suspend fun install(progress: (String, Float?) -> Unit) = installFrom(null, progress)

    suspend fun installFrom(source: Uri?, progress: (String, Float?) -> Unit) = withContext(Dispatchers.IO) {
        installArchive(source?.let { uri -> { context.contentResolver.openInputStream(uri) ?: throw IOException("无法读取离线包") } }, progress)
    }

    internal suspend fun installArchive(offline: (() -> InputStream)?, progress: (String, Float?) -> Unit) = prepare.withLock {
        if (installed()) {
            addons.ensureDefaults { progress("正在准备 cjkfonts、Mono 和 Gecko", it) }
            return@withLock
        }
        check(loader.canExecute()) { "安装包缺少 ARM64 加载器" }
        base.mkdirs()
        val staging = File(base, "installing")
        cleanWineTree(staging)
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
            for (dir in listOf("proc", "dev", "sys", "tmp/shm", "tmp/.X11-unix", "mnt/exchange", "exchange")) File(candidate, dir).mkdirs()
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
            File(candidate, "etc/security/cacerts").mkdirs()
            home.mkdirs()
            progress("正在验证 Wine 加载器", null)
            val check = command(candidate, null, listOf("--version")).start()
            try {
                check(check.waitFor(40, TimeUnit.SECONDS) && check.exitValue() == 0 &&
                    check.inputStream.bufferedReader().use { it.readText() }.contains("wine-10.10")) { "Wine 加载器自检失败" }
            } finally { if (check.isAlive) check.destroyForcibly() }
            currentCoroutineContext().ensureActive()
            WineAddons(context, base, candidate).ensureDefaults { progress("正在准备 cjkfonts、Mono 和 Gecko", it) }
            currentCoroutineContext().ensureActive()
            File(candidate, ".ready").writeText(revision)
            cleanWineTree(root)
            Os.rename(candidate.path, root.path)
        } finally { cleanWineTree(staging) }
    }

    fun hasOfficeClient(id: Int) = File(containers,
        "$id/home/.wine/drive_c/Program Files/Common Files/Microsoft Shared/ClickToRun/OfficeClickToRun.exe").isFile

    private suspend fun waitOfficeProcess(id: Int, process: Process, mode: WineBootstrap, interval: Int,
        onWaiting: (Int) -> Unit) {
        var previous = emptySet<WineHelper>()
        val resumed = mutableSetOf<WineHelper>()
        var elapsed = 0
        try {
            while (!process.waitFor(interval.toLong(), TimeUnit.SECONDS)) {
                currentCoroutineContext().ensureActive()
                elapsed += interval
                val stopped = stoppedHelpers(id, mode)
                for (helper in stopped.intersect(previous)) {
                    if (process.isAlive && resumed.add(helper)) resumeHelper(id, helper, mode)
                }
                previous = stopped
                onWaiting(elapsed)
            }
        } finally { if (process.isAlive) process.destroy() }
    }

    // Read just the selected build's descriptor. Ignore unsupported CAB layouts
    // and let ODT perform its own checks. Never reuse another source's result.
    private suspend fun checkOfficeSource(dir: File, media: OfficeMedia, edition: OfficeEdition) {
        val drive = File(dir, "home/.wine/drive_c")
        val temp = Files.createTempDirectory(drive.toPath(), "mt-source-").toFile()
        try {
            val name = "VersionDescriptor.xml"
            val process = run(dir, listOf("C:\\windows\\system32\\cabarc.exe", "X", media.versionCabinet, name,
                "C:\\${temp.name}\\"))
            waitOfficeProcess(dir.name.toInt(), process, WineBootstrap.OFFICE, 1) {
                check(it < 30) { "检查 Office 安装源超时，请关闭容器后重试" }
            }
            val file = File(temp, name)
            if (process.exitValue() == 0 && file.isFile && file.length() in 1..262144L && !Files.isSymbolicLink(file.toPath())) {
                OfficeChannel.fromDescriptor(file.readText(), media.version)?.checkProduct(edition)
            }
        } finally { cleanWineTree(temp) }
    }

    // ODT relies on its working directory, elevation relaunch and the real process exit status.
    // Keep the deployment file private to the prefix. A separate Explorer launcher exits early.
    suspend fun deployOffice(id: Int, selection: OfficeSelection, status: (String) -> Unit) {
        val dir = container(id)
        check(office.owns(dir) && runners.current(dir) == WineRunner.OFFICE) { "请切换到 Wine4Office 运行时" }
        check(!hasOfficeClient(id) && officePrograms(id).isEmpty()) { "此容器已有 Office 组件，请新建 Office 容器" }
        val media = OfficeMedia.find(home).firstOrNull { it.matches(selection) }
            ?: error("找不到完整的 Office 离线源，请检查 D 盘的 Downloads 目录")
        check(dir.usableSpace >= 8L * 1024 * 1024 * 1024) { "请确保有至少 8 GiB 可用空间" }
        configure(dir, WineProfile(sound = false))
        status("正在检查 Office 更新通道")
        checkOfficeSource(dir, media, selection.edition)
        val drive = File(dir, "home/.wine/drive_c")
        val xml = File.createTempFile("mt-office-", ".xml", drive)
        try {
            xml.writeText(media.configuration(selection))
            val setup = command(root, dir, listOf(media.setupPath, "/configure", "C:\\${xml.name}"))
                .directory(media.setup.parentFile).redirectOutput(File("/dev/null")).apply {
                    // The manager disables the CLR for deployment. Preserve Mono for normal apps.
                    environment()["WINEDLLOVERRIDES"] = environment()["WINEDLLOVERRIDES"] + ";mscoree=;mshtml=b"
                }.start()
            waitOfficeProcess(id, setup, WineBootstrap.ODT, 2) { elapsed ->
                val phase = when {
                    File(drive, "Program Files/Microsoft Office/root/Office16/WINWORD.EXE").isFile -> "正在注册 Office 组件"
                    hasOfficeClient(id) -> "正在部署 Office 文件"
                    else -> "正在准备 Office 安装程序"
                }
                status("$phase · 已等待 $elapsed 秒")
            }
            check(setup.exitValue() == 0) { "Office 安装失败（退出码 ${setup.exitValue()}），请检查安装源和产品版本" }
            val missing = listOf("Word", "Excel", "PowerPoint") - officePrograms(id).keys
            check(missing.isEmpty()) { "安装已退出，未检测到${missing.joinToString("、")}" }
        } finally { xml.delete() }
    }

    fun isOffice(id: Int) = office.owns(File(containers, id.toString()))

    fun officeEditions(id: Int) = try {
        WineOfficeRegistry.editions(File(containers, id.toString()))
    } catch (_: IOException) { emptyList() }

    fun officePrograms(id: Int): Map<String, String> {
        val drive = File(containers, "$id/home/.wine/drive_c")
        val result = linkedMapOf<String, String>()
        val programs = mapOf("Word" to "WINWORD", "Excel" to "EXCEL", "PowerPoint" to "POWERPNT",
            "Outlook" to "OUTLOOK", "OneNote" to "ONENOTE", "Access" to "MSACCESS", "Visio" to "VISIO")
        for (folder in listOf("Program Files", "Program Files (x86)")) {
            for (path in listOf("root/Office16", "Office16", "Office15", "Office14")) {
                val dir = File(drive, "$folder/Microsoft Office/$path")
                val files = dir.listFiles() ?: continue
                for ((name, exe) in programs) {
                    val file = files.firstOrNull { it.name.equals("$exe.exe", ignoreCase = true) } ?: continue
                    if (file.isFile) result.putIfAbsent(name, "C:\\" + file.relativeTo(drive).path.replace('/', '\\'))
                }
            }
        }
        return result
    }

    suspend fun installOffice(source: (() -> InputStream)?, progress: (Float) -> Unit) = prepareOffice.withLock {
        check(installed()) { "请先安装 Wine" }
        office.install(source, progress) { candidate ->
            val check = command(root, null, listOf("--version"), runner = candidate).start()
            try {
                check(check.waitFor(40, TimeUnit.SECONDS) && check.exitValue() == 0 &&
                    check.inputStream.bufferedReader().use { "11.14" in it.readText() }) { "Wine4Office 加载器自检失败" }
            } finally { if (check.isAlive) check.destroyForcibly() }
        }
    }

    suspend fun prepareDefaults(progress: (Float) -> Unit = {}) = prepare.withLock {
        check(installed()) { "Wine 未安装" }
        addons.ensureDefaults(progress)
    }

    fun installedAddons(id: Int) = addons.installed(File(containers, id.toString()))

    suspend fun changeAddon(id: Int, addon: WineAddon, remove: Boolean, source: (() -> InputStream)?, progress: (Float) -> Unit) {
        val dir = container(id)
        prepare.withLock {
            addons.change(dir, addon, remove, source, progress)
        }
    }

    suspend fun installRunner(version: WineRunner, source: (() -> InputStream)?, progress: (Float) -> Unit) = runnerInstall.withLock {
        check(installed()) { "Wine 尚未安装" }
        prepare.withLock { prepareTools() }
        runners.install(version, source, progress) { candidate ->
            prepareRunner(version, candidate)
            val process = command(root, null, listOf("--version"), runner = candidate).start()
            try {
                check(process.waitFor(40, TimeUnit.SECONDS) && process.exitValue() == 0 &&
                    process.inputStream.bufferedReader().use { version.signature in it.readText() }) { "${version.label} 加载器自检失败" }
            } finally { if (process.isAlive) process.destroyForcibly() }
        }
    }

    private fun hasProcesses(id: Int) = File("/proc").listFiles().orEmpty().any { proc ->
        val pid = proc.name.toIntOrNull() ?: return@any false
        runCatching { Os.stat(proc.path).st_uid }.getOrNull() == android.os.Process.myUid() && windowOwner(pid) == id
    }

    private fun requireStopped(id: Int) {
        check(!hasProcesses(id)) { "容器仍有后台进程，请等待退出或通过任务管理器关闭后重试" }
    }

    fun files(id: Int): WineFiles {
        require(id > 0)
        return WineFiles(File(containers, "$id/home/.wine/drive_c"), home)
    }

    suspend fun deleteContainer(id: Int, retire: () -> Unit) = prepare.withLock {
        require(id > 0)
        requireStopped(id)
        retire()
        val dir = File(containers, id.toString())
        profiles.remove(dir)
        dllOverrides.remove(dir)
        for (suffix in listOf("", ".new", ".restoring", ".previous")) cleanWineTree(File(containers, "$id$suffix"))
        cleanWineTree(File(base, "snapshots/$id"))
    }

    suspend fun switchRunner(id: Int, version: WineRunner, state: WineState) {
        check(runners.installed(version)) { "请先安装 ${version.label}" }
        check(version != WineRunner.OFFICE || isOffice(id)) { "请新建专用 Office 容器" }
        val dir = container(id, initial = version)
        prepare.withLock {
            if (runners.current(dir) == version) return@withLock
            requireStopped(id)
            addons.recover(dir)
            snapshots.switchRunner(id, state) { runners.populate(it, version) }
            profiles.remove(dir)
            dllOverrides.remove(dir)
        }
    }

    suspend fun snapshot(id: Int, action: SnapshotAction, value: String, state: WineState, apply: (WineState) -> Unit) {
        val dir = container(id)
        prepare.withLock {
            // A background Wine process may outlive its launcher and last visible tab.
            if (action != SnapshotAction.DELETE) requireStopped(id)
            addons.recover(dir)
            when (action) {
                SnapshotAction.CREATE -> snapshots.create(id, value, state)
                SnapshotAction.RESTORE -> {
                    snapshots.restore(id, value, state, apply)
                    profiles.remove(dir)
                    dllOverrides.remove(dir)
                }
                SnapshotAction.DELETE -> snapshots.delete(id, value)
            }
        }
    }

    suspend fun container(id: Int, createOffice: Boolean = false, initial: WineRunner = WineRunner.WINLATOR): File = prepare.withLock {
        require(id > 0)
        check(installed()) { "Wine 未安装" }
        val path = File(containers, id.toString())
        if (path.isDirectory) {
            check(!createOffice || office.owns(path)) { "请使用新的 Wine4Office 容器" }
            return@withLock path
        }
        if (createOffice) check(office.installed()) { "请先安装 Wine4Office" }
        val temp = File(containers, "$id.new")
        cleanWineTree(temp)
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
        if (createOffice) {
            // Initialize a new prefix with the same builtins used at launch.
            prepareTools()
            prepareRunner(WineRunner.OFFICE, office.runner)
            office.initialize(temp)
        } else if (initial != WineRunner.WINLATOR) runners.populate(temp, initial)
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

    // Some Box64 children stop before Wine installs its signal handlers. Only
    // consider single-threaded bootstrap helpers from this exact bound prefix.
    internal fun stoppedHelpers(id: Int, mode: WineBootstrap): Set<WineHelper> = buildSet {
        val uid = android.os.Process.myUid()
        for (proc in File("/proc").listFiles().orEmpty()) {
            val pid = proc.name.toIntOrNull() ?: continue
            if (runCatching { Os.stat(proc.path).st_uid }.getOrNull() != uid) continue
            val helper = stoppedHelper(proc, pid, id, mode) ?: continue
            add(helper)
        }
    }

    private fun stoppedHelper(proc: File, pid: Int, id: Int, mode: WineBootstrap): WineHelper? = runCatching {
        val stat = File(proc, "stat").readText().substringAfterLast(") ")
        if (!stat.startsWith("T ")) return null
        val status = File(proc, "status").readText()
        val args = File(proc, "cmdline").readText().split('\u0000')
        if (!isStoppedWineHelper(args, status, mode) || windowOwner(pid) != id) return null
        // Field 22 is starttime, measured in clock ticks since boot.
        WineHelper(pid, stat.split(' ')[19].toLong())
    }.getOrNull()

    internal fun resumeHelper(id: Int, helper: WineHelper, mode: WineBootstrap): Boolean {
        if (stoppedHelper(File("/proc/${helper.pid}"), helper.pid, id, mode) != helper) return false
        return runCatching { Os.kill(helper.pid, OsConstants.SIGCONT) }.isSuccess
    }

    // An implicit Wine desktop is terminated by the Winlator build after startup.
    // Starting Explorer explicitly keeps its InputOnly clip window alive. Without
    // a desktop size, Wine still maps each top-level window separately.
    fun launch(container: File, args: List<String>, directory: File? = null): Process {
        val desktop = profiles[container]?.desktopArgument(runners.current(container), args.firstOrNull()) ?: "/desktop"
        val builder = command(root, container, listOf("C:\\windows\\system32\\explorer.exe", desktop) + args)
        if (directory != null) builder.directory(directory)
        return builder.redirectOutput(File("/dev/null")).start()
    }

    fun run(container: File, args: List<String>, server: Boolean = false, diagnostic: File? = null): Process {
        val builder = command(root, container, args, server)
        return builder.redirectOutput(diagnostic ?: File("/dev/null")).start()
    }

    private fun command(fs: File, container: File?, args: List<String>, server: Boolean = false,
        runner: File? = container?.let(runners::current)?.takeUnless { it == WineRunner.WINLATOR }?.let(runners::directory)): ProcessBuilder {
        val cmd = mutableListOf(loader.path, "-s", "-r", fs.path)
        val profile = container?.let { profiles[it] }
        val nativeDlls = container?.let { dllOverrides[it] }.orEmpty()
        fun bind(from: String, to: String) { cmd.addAll(listOf("-b", "$from:$to")) }
        for (path in listOf("/dev", "/proc", "/sys")) bind(path, path)
        if (runner != null) bind(runner.path, "/opt/wine:ro")
        if (container != null) {
            bind(File(container, "home").path, "/home/xuser")
            bind(File(container, "tmp").path, "/tmp")
            if (profile?.display == WineDisplay.WAYLAND) {
                bind(File(context.applicationInfo.dataDir, "share").path, "/usr/share/warp-display")
                bind(File(context.filesDir, "xwayland/share/xkeyboard-config-2").path, "/usr/share/X11/xkb:ro")
            } else bind(File(context.applicationInfo.dataDir, "share/xtmp/.X11-unix").path, "/tmp/.X11-unix")
            if (profile != null) bind(tools.path, "/opt/mt-tools:ro")
            if (profile?.gpu == true) bind(gpu.path, "/opt/mt-gpu:ro")
            if (profile != null) {
                if (profile.usesTurnip && profile.turnipBuild.isNotEmpty()) {
                    bind(drivers.resolve(WineDriver.TURNIP, profile.turnipBuild).path, "${WineDriver.TURNIP.mount}:ro")
                }
                if (profile.display == WineDisplay.X11 && profile.gl != WineGl.DEFAULT && profile.glBuild.isNotEmpty()) {
                    bind(drivers.resolve(WineDriver.GL, profile.glBuild).path, "${WineDriver.GL.mount}:ro")
                }
            }
            // Give tawcroot a guest path for reverse lookup of open D: descriptors.
            bind(home.path, "/mnt/exchange")
            // wineserver resolves the relative dosdevices/d: symlink to /exchange
            // in the guest when renaming a temporary file over a document.
            bind(home.path, "/exchange")
            if (runner == office.runner) systemRoots?.let { bind(it.path, "/etc/security/cacerts:ro") }
            if (File("/system/fonts").isDirectory) bind("/system/fonts", "/system/fonts:ro")
        }
        cmd.addAll(listOf("--", "/usr/local/bin/box64", if (server) "/opt/wine/bin/wineserver" else "/opt/wine/bin/wine"))
        cmd.addAll(args)
        return ProcessBuilder(cmd).directory(File(container ?: fs, "tmp")).redirectErrorStream(true).apply {
            environment().clear()
            environment().putAll(mapOf(
                "HOME" to "/home/xuser", "USER" to "xuser", "LANG" to "C.UTF-8", "TMPDIR" to "/tmp",
                "WINEPREFIX" to "/home/xuser/.wine", "PATH" to "/opt/wine/bin:/usr/local/bin:/usr/bin",
                "LD_LIBRARY_PATH" to "/opt/mt-tools/lib:/usr/lib", "LD_PRELOAD" to "/usr/lib/mt-pe.so",
                "BOX64_LD_LIBRARY_PATH" to "/lib/x86_64-linux-gnu", "BOX64_LOG" to "0", "BOX64_NOBANNER" to "1",
                // The Winlator libc expects a SysV SHM broker address. TAWC does not provide
                // that broker. A missing socket lets Wine use ordinary X11 image transfer.
                "ANDROID_SYSVSHM_SERVER" to "/tmp/.sysvshm", "BOX64_DYNACACHE" to "0", "BOX64_DYNAREC_NOHOSTEXT" to "lrcpc2",
                "WINEDEBUG" to "-all",
            ))
            val config = profile ?: WineProfile(sound = false)
            val officeGl = runner == office.runner && config.display == WineDisplay.X11 && config.gl == WineGl.DEFAULT
            environment().putAll((if (officeGl) config.copy(gl = WineGl.SOFTPIPE, glBuild = "") else config).environment(nativeDlls))
            if (runner == office.runner && container != null && profile != null && !server) {
                val officePath = args.firstOrNull { it.startsWith("C:\\Program Files", true) &&
                    it.contains("\\Microsoft Office\\", true) && it.endsWith(".exe", true) }
                if (officePath != null) {
                    val folder = officePath.substringBeforeLast('\\')
                    val sdk = "$folder\\WinAppSDK\\"
                    if (File(container, "home/.wine/drive_c/" + sdk.drop(3).replace('\\', '/')).isDirectory) {
                        environment()["OFFICE_WINAPPSDK_RUNTIME_DIR"] = sdk
                    }
                    environment()["WINEDLLOVERRIDES"] = environment()["WINEDLLOVERRIDES"] + ";riched20=n,b;mshtml=b"
                    if (!config.gpu) environment()["WINE_D3D_CONFIG"] = config.officeD3dConfig
                }
            }
            if (runner != null && profile != null) {
                environment()["LD_PRELOAD"] = "/opt/mt-tools/office/mt-pe.so"
            }
            if (profile?.display == WineDisplay.X11) {
                // XWayland shares one rotating output. A container may have other windows
                // larger than the focused one, including a 100% view in the other orientation.
                val metrics = context.resources.displayMetrics
                val edge = if (android.os.Build.VERSION.SDK_INT >= 30) {
                    val bounds = context.getSystemService(android.view.WindowManager::class.java).maximumWindowMetrics.bounds
                    maxOf(bounds.width(), bounds.height())
                } else maxOf(metrics.widthPixels, metrics.heightPixels)
                environment()["WINE_TAWC_MAX_EDGE"] = edge.coerceIn(1024, 8192).toString()
            }
        }
    }
}
