package dev.warpterminal.mobile

import android.app.ActivityManager
import android.content.Context
import android.system.Os
import java.io.File
import java.io.IOException
import android.system.OsConstants
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.delay
import kotlin.concurrent.thread
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import android.os.Build

internal enum class UmlAction(val request: String) {
    DOCKER("start-docker"), MOUSEPAD("mousepad"), CHROMIUM("chromium"),
    VIRGL("virgl"),
    CHROMIUMGPU("chromium-gpu"), DESKTOP("app"), SHUTDOWN("shutdown"),
}

internal fun umlSupported() = Build.VERSION.SDK_INT >= 30 && "arm64-v8a" in Build.SUPPORTED_ABIS &&
    Os.sysconf(OsConstants._SC_PAGESIZE) in setOf(4096L, 16384L)

internal class UmlEnvironment(private val context: Context, internal val videoPlayer: UmlVideoPlayer = UmlVideoPlayer()) : LinuxRuntime {
    private val templateBytes = diskRange.first * GIB

    private val base = File(context.filesDir, "uml")
    private val runtimeDir = File(context.cacheDir, "um")
    private val umlLog = File(runtimeDir, "uml-kernel.log")
    private val shared = File(base, "shared")
    private val control = File(shared, "control")
    override val home = File(shared, "exchange")
    private val suffix = if (Os.sysconf(OsConstants._SC_PAGESIZE) == 16384L) "16k" else ""
    private val disk = File(base, "debian.ext4")
    private val kernel = File(context.applicationInfo.nativeLibraryDir, "libuml$suffix.so")
    private val stub = File(context.applicationInfo.nativeLibraryDir, "libstub$suffix.so")
    private val network = File(context.applicationInfo.nativeLibraryDir, "libumnetx.so")
    private val console = File(context.applicationInfo.nativeLibraryDir, "libumlconsole.so")
    private val preferences = context.getSharedPreferences("uml", Context.MODE_PRIVATE)
    private var active by mutableStateOf(false)
    @Volatile private var guest: Process? = null
    @Volatile private var guestReady = CompletableDeferred<Process?>()
    private var networkProcess: Process? = null
    private val installationMutex = Mutex()
    private val waySocket = File(runtimeDir, "way.sock")
    private val wayMutex = Mutex()
    private var waypipe: Process? = null
    private val wakeSocket = File(runtimeDir, "wake.sock")
    private val shellSocket = File(runtimeDir, "shell.sock")
    private var shells: UmlShellHub? = null
    private var wake: UmlWake? = null
    private var requestObserver: android.os.FileObserver? = null
    private val mediaSocket = File(runtimeDir, "media.sock")
    private var mediaBridge: UmlMediaBridge? = null
    private val gpuSocket = File(runtimeDir, "gpu.sock")
    private val gpuMutex = Mutex()
    @Volatile private var renderer: Process? = null
    var gpuDriver by mutableStateOf<String?>(null)
        private set

    // Prefer native Wayland for new disks. Existing disks retain their original init and X11 defaults.
    var nativeWayland by mutableStateOf(preferences.getBoolean("nativeWayland",
        !disk.exists() || File(base, "wayland-supported").isFile))
        private set

    fun setWaylandWhileStopped(enabled: Boolean) {
        if (running()) return
        nativeWayland = enabled
        preferences.edit().putBoolean("nativeWayland", enabled).apply()
    }

    var ports by mutableStateOf(UmlPort.restore(preferences.getString("portMappings", null)))
        private set
    var boundPorts by mutableStateOf<Set<Int>?>(null)
        private set

    fun setPortsWhileStopped(value: List<UmlPort>) {
        if (running() || !UmlPort.valid(value)) return
        ports = value.toList()
        preferences.edit().putString("portMappings", UmlPort.encode(ports)).apply()
    }

    var systemd by mutableStateOf(preferences.getBoolean("systemd", true))
        private set

    fun setSystemdWhileStopped(enabled: Boolean) {
        if (running()) return
        systemd = enabled
        preferences.edit().putBoolean("systemd", enabled).apply()
    }

    var keepScreenOn by mutableStateOf(preferences.getBoolean("keepScreenOn", false))
        private set

    fun changeKeepScreenOn(enabled: Boolean) {
        keepScreenOn = enabled
        preferences.edit().putBoolean("keepScreenOn", enabled).apply()
    }

    var vulkanIcd by mutableStateOf(preferences.getBoolean("vulkanIcd", false))
        private set

    fun setVulkanWhileStopped(enabled: Boolean) {
        if (running()) return
        vulkanIcd = enabled
        preferences.edit().putBoolean("vulkanIcd", enabled).apply()
    }

    var directDisplay by mutableStateOf(preferences.getBoolean("directDisplay", true))
        private set
    var presentation by mutableStateOf<String?>(null)
        private set

    fun setDirectDisplayWhileStopped(enabled: Boolean) {
        if (running()) return
        directDisplay = enabled
        preferences.edit().putBoolean("directDisplay", enabled).apply()
    }

    val limits = run {
        val memory = ActivityManager.MemoryInfo()
        context.getSystemService(ActivityManager::class.java).getMemoryInfo(memory)
        val cores = Os.sysconf(OsConstants._SC_NPROCESSORS_CONF).toInt()
        UmlLimits(if (cores > 0) cores else Runtime.getRuntime().availableProcessors(),
            (memory.totalMem / (1024 * 1024)).toInt())
    }
    val minimumDiskGiB get() = UmlDiskImage.capacity(disk.length()) ?: diskRange.first
    val supportsGrowth get() = !disk.exists() || File(base, "grow-supported").isFile ||
        File(control, "grow-supported").isFile
    val growthFailed get() = File(control, "grow-failed").isFile
    var resources by mutableStateOf(limits.restore(
        preferences.getInt("cpus", 1),
        preferences.getInt("memoryMiB", 0).takeIf { it > 0 },
        preferences.getString("memory", null),
        maxOf(preferences.getInt("diskGiB", 16).takeIf { it in diskRange } ?: 16, minimumDiskGiB),
        preferences.getBoolean("parallelStub", false),
        preferences.getBoolean("preferSharedRam", true),
    ))
        private set

    fun setResourcesWhileStopped(value: UmlResources) {
        if (running() || !limits.accepts(value) || value.diskGiB < minimumDiskGiB ||
            (value.diskGiB != minimumDiskGiB && !supportsGrowth)) return
        resources = value
        preferences.edit().putInt("cpus", value.cpus).putInt("memoryMiB", value.memoryMiB)
            .putInt("diskGiB", value.diskGiB).putBoolean("parallelStub", value.parallelStub)
            .putBoolean("preferSharedRam", value.preferSharedRam).remove("memory").apply()
    }

    override fun installed(): Boolean = disk.isFile && UmlDiskImage.capacity(disk.length()) != null

    override fun prepareRunner() {
        if (!umlSupported()) throw IOException("UML 需要 ARM64 Android 11 或更高版本和 4 或 16 KiB 系统页")
        if (!kernel.canExecute() ||
            !stub.canExecute() || !network.canExecute() || !console.canExecute()
        ) throw IOException("UML 内核、stub 或 umnetx 缺失，请重新构建 APK")
        directory(base)
        directory(home)
        directory(control)
        directory(runtimeDir)
    }

    override suspend fun install(progress: (String, Float?) -> Unit) = installationMutex.withLock {
        withContext(Dispatchers.IO) {
            prepareRunner()
            if (installed()) return@withContext
            if (disk.exists()) throw IOException("UML 磁盘大小异常，为保留原文件，安装已停止")
            if (base.usableSpace < 3L * 1024 * 1024 * 1024) {
                throw IOException("准备 UML Debian 需要至少 3 GiB 可用空间")
            }
            progress("正在校验 UML Debian Docker 磁盘", null)
            val expected = expectedRootfsDigest()
            val image = File(base, "debian.ext4.next")
            val coroutine = currentCoroutineContext()
            try {
                progress("正在准备独立的 UML Debian 环境", null)
                context.assets.open("generated/uml/debian-docker.imgz").use { source ->
                    UmlDiskImage.inflate(source, image, expected, templateBytes) { coroutine.ensureActive() }
                }
                if (image.length() != templateBytes) {
                    throw IOException("UML Debian 磁盘大小不符，APK 必须携带 16 GiB ext4 镜像")
                }
                coroutine.ensureActive()
                File(base, "wayland-supported").createNewFile()
                File(base, "grow-supported").createNewFile()
                Os.rename(image.path, disk.path)
            } finally {
                image.delete()
            }
        }
    }

    // Called on the service main thread before accepting requests for this boot.
    fun beginSession() {
        check(!active)
        guestReady = CompletableDeferred()
        active = true
    }

    // spawn runs on IO. No request may be submitted until guest is live.
    private fun resetMarkers() {
        val markers = control.list().orEmpty().filter {
            it.startsWith("req-app-") || it.startsWith("req-shell-") || it.startsWith("live-shell-")
        } + listOf("shell-v1", "browser-v1") +
            UmlAction.entries.map { "req-${it.request}" } +
            listOf("native-wayland", "wayland-ready", "wayland-v6", "wayland-gpu-v7", "wayland-gpu-v8", "wayland-gpu-v10", "wayland-gpu-v11", "wayland-gpu-v12", "wayland-gpu-v13", "wayland-gpu-v16", "wayland-gpu-v17", "wayland-gpu-v17r2", "wayland-gpu-v17r3", "wayland-gpu-v17r4", "wayland-gpu-v17r5", "wayland-gpu-v17r6", "wayland-gpu-v17r7", "wayland-gpu-v17r8", "wayland-gpu-gl43-va1",
                "wayland-gpu-resize-v1", "desktop-gpu-v1", "dock-render-v1", "apps-render-v1", "desktop-vulkan", "virgl-installed", "virgl-ready", "virgl-dock-v4", "virgl-icd-v5")
        for (name in markers) {
            val marker = File(control, name)
            if (!marker.delete() && marker.exists()) throw IOException("UML 控制目录不可写")
        }
        if (nativeWayland) File(control, "native-wayland").createNewFile()
    }

    override fun spawn(directory: String): Process {
        prepareRunner()
        if (!installed()) throw IOException("请先安装 UML Debian 环境")
        if (guest?.isAlive == true) throw IOException("UML 客体已在运行。请切回现有会话或正常关闭客体。")
        resetMarkers()
        val grow = File(control, "grow-root")
        val requested = resources.diskGiB
        if (requested > minimumDiskGiB && !supportsGrowth) throw IOException("请先更新 UML 启动脚本")
        if (UmlDiskImage.prepareCapacity(disk, requested)) {
            grow.createNewFile()
        } else if (grow.exists() && !grow.delete()) throw IOException("无法清除磁盘扩容请求")
        cleanupSockets()
        val netSocket = File(runtimeDir, "net.sock")
        val umlSocket = File(runtimeDir, "uml.sock")
        val netLog = File("/dev/null")
        val forwards = UmlPort.arguments(ports)
        val portStatus = File(runtimeDir, "bound-ports")
        portStatus.delete()
        val helper = ProcessBuilder(listOf(network.path, "--listen", netSocket.path) + forwards)
            .directory(runtimeDir)
            .redirectErrorStream(true)
            .redirectOutput(netLog)
            .apply {
                if (forwards.isNotEmpty()) environment()["UMNETX_PORT_STATUS"] = portStatus.path
                environment()["UMNETX_LOG_PATH"] = netLog.path
                environment()["UMNETX_WAKE_PATH"] = wakeSocket.path
                environment()["UMNETX_SHELL_PATH"] = shellSocket.path
                environment()["UMNETX_MEDIA_PATH"] = mediaSocket.path
                environment()["UMNETX_VIRGL_PATH"] = gpuSocket.path
                if (nativeWayland) {
                    environment()["UMNETX_WAYLAND_PATH"] = waySocket.path
                } else {
                    environment()["UMNETX_X11_PATH"] = File(context.applicationInfo.dataDir,
                        "share/xtmp/.X11-unix/X0").path
                }
            }
            .start()
        networkProcess = helper
        val deadline = System.nanoTime() + 5_000_000_000L
        while (!netSocket.exists() && helper.isAlive && System.nanoTime() < deadline) Thread.sleep(25)
        if (!helper.isAlive || !netSocket.exists()) {
            helper.destroyForcibly()
            networkProcess = null
            throw IOException("umnetx 未能建立 BESS 监听 socket。请重新启动。")
        }
        // The relay finishes its private status file before creating net.sock.
        if (forwards.isNotEmpty()) {
            boundPorts = runCatching { portStatus.readLines().mapNotNull { it.toIntOrNull() }.toSet() }
                .getOrDefault(emptySet())
            portStatus.delete()
        }
        val hostLimit = UmlHostCpu.read()?.ceiling
        val kernelArguments = listOf(kernel.path) + resources.kernelArgs + listOfNotNull(
            hostLimit?.let { "uml_host_cpus=$it" },
            "seccomp=auto",
            "stub_exe=${stub.path}",
            "ubd0=${disk.path}",
            "root=/dev/ubda",
            "rw",
            "init=/umarm-init",
            if (systemd) "uml_init=systemd" else "uml_init=legacy",
            "hostfs=${shared.path}",
            "vec0:transport=bess,mtu=7600,src=${umlSocket.path},dst=${netSocket.path},mac=02:00:00:00:00:01",
            "panic=-1",
            "con=null",
            "con0=fd:0,fd:1",
        )
        return try {
            wake = runCatching { UmlWake(wakeSocket) }.getOrNull()
            if (BuildConfig.DEBUG) {
                requestObserver = object : android.os.FileObserver(control, android.os.FileObserver.DELETE) {
                    override fun onEvent(event: Int, path: String?) {
                        if (path?.startsWith("req-") == true) android.util.Log.d("UmlLaunch", "accepted")
                    }
                }.apply { startWatching() }
            }
            ProcessBuilder(listOf(console.path) + kernelArguments)
                .directory(base)
                .apply {
                    environment().clear()
                    environment()["HOME"] = base.path
                    environment()["TMPDIR"] = runtimeDir.path
                    environment()["PATH"] = "/system/bin:/system/xbin"
                    environment()["LANG"] = "C.UTF-8"
                    redirectError(umlLog)
                }
                .start()
                .also {
                    guest = it
                    guestReady.complete(it)
                }
        } catch (failure: Exception) {
            helper.destroyForcibly()
            networkProcess = null
            cleanupSockets()
            throw failure
        }
    }

    // Empty, fixed-name markers coalesce duplicate requests. No shell input crosses this boundary.
    val desktop = UmlDesktop(File(control, "apps.json"))

    suspend fun awaitGuest() = guestReady.await()

    suspend fun openShell(use: suspend (android.net.LocalSocket) -> Unit) = withContext(Dispatchers.IO) {
        val session = awaitGuest() ?: throw IOException("UML 启动失败")
        val deadline = System.nanoTime() + 45_000_000_000L
        while (!File(control, "shell-v1").isFile) {
            if (liveGuest() !== session) throw IOException("UML 已关闭")
            if (hasVirglTools() || System.nanoTime() >= deadline) {
                offerSessionTools()
                throw IOException("请先从控制目录离线更新 Wayland 工具和启动脚本，重启 UML 后再新建 Bash。")
            }
            delay(100)
        }
        val hub = synchronized(this@UmlEnvironment) {
            check(liveGuest() === session) { "UML 已关闭" }
            shells ?: UmlShellHub(shellSocket, control).also { shells = it }
        }
        hub.connect({ wake?.signal() }, use)
    }

    suspend fun renderingHint(key: String?): DesktopRendering = withContext(Dispatchers.IO) {
        val current = File(control, "apps-render-v1")
        if (key == null || !hasDesktopGpu() || !current.isFile) return@withContext DesktopRendering.DEFAULT
        try {
            desktop.snapshot().firstOrNull { it.id == key }?.desktopRendering
                ?.takeIf { current.isFile } ?: DesktopRendering.DEFAULT
        } catch (error: Exception) {
            if (error is kotlinx.coroutines.CancellationException) throw error
            DesktopRendering.DEFAULT
        }
    }

    fun liveGuest() = guest?.takeIf { it.isAlive }

    @Synchronized fun request(action: UmlAction, desktopKey: String? = null, session: Process? = guest,
        rendering: DockRendering = DockRendering.DEFAULT) {
        check(session != null && guest === session && session.isAlive) { "UML 客体尚未启动" }
        val marker = action.launchMarker(desktopKey, rendering)
        if (File(control, marker).createNewFile() || action == UmlAction.SHUTDOWN) {
            if (BuildConfig.DEBUG) android.util.Log.d("UmlLaunch", "requested")
            wake?.signal()
        }
    }

    suspend fun requestShutdown(session: Process): Boolean {
        request(UmlAction.SHUTDOWN, session = session)
        val marker = File(control, UmlAction.SHUTDOWN.launchMarker(null, DockRendering.DEFAULT))
        return awaitShutdownRequest(marker, this) { liveGuest() === session }
    }

    // Only an explicit Wayland launch exposes the compositor to this guest.
    suspend fun startWayland() = wayMutex.withLock {
        val session = guest ?: throw IOException("等待 UML 启动后再试")
        check(nativeWayland)
        withContext(Dispatchers.IO) {
            val capability = File(control, "wayland-v6")
            for (attempt in 1..200) {
                check(guest === session && session.isAlive) { "UML 已关闭" }
                if (capability.isFile) break
                delay(100)
            }
            if (!capability.isFile) {
                offerWaylandGpu()
                throw IOException("未检测到 Wayland 支持。旧磁盘请按构建说明离线升级，或关机后选择 X11 兼容模式。")
            }
            val process = synchronized(this@UmlEnvironment) {
                check(guest === session && session.isAlive) { "UML 已关闭" }
                waypipe?.takeIf { it.isAlive } ?: launchWaypipe().also { waypipe = it }
            }
            val deadline = System.nanoTime() + 5_000_000_000L
            while (!waySocket.exists() && process.isAlive && System.nanoTime() < deadline) delay(25)
            synchronized(this@UmlEnvironment) {
                check(guest === session && session.isAlive && waypipe === process) { "UML 已关闭" }
                if (!process.isAlive || !waySocket.exists()) {
                    process.destroyForcibly()
                    throw IOException("Waypipe 未能启动，请重新打开程序。")
                }
                Os.chmod(waySocket.path, OsConstants.S_IRUSR or OsConstants.S_IWUSR)
                File(control, "wayland-ready").createNewFile()
            }
        }
    }

    private fun launchWaypipe(): Process {
        val binary = File(context.applicationInfo.nativeLibraryDir, "libwaypipe.so")
        val share = File(context.applicationInfo.dataDir, "share")
        waySocket.delete()
        File(control, "wayland-ready").delete()
        return ProcessBuilder(binary.path, "--no-gpu", "--compress", "none", "--threads", "2",
            "--socket", waySocket.path, "client").directory(runtimeDir).apply {
            environment()["WAYLAND_DISPLAY"] = File(share, "wayland-0").path
            environment()["XDG_RUNTIME_DIR"] = share.path
        }.redirectErrorStream(true).redirectOutput(File("/dev/null")).start()
    }

    // The guest cannot start a renderer by sending packets. Only an explicit dock
    // request starts the listener, in the app cache, for the current UML process.
    suspend fun startVirgl(enableIcd: Boolean = vulkanIcd) = gpuMutex.withLock {
        val session = guest ?: throw IOException("等待 UML 启动后再试")
        withContext(Dispatchers.IO) {
            val process = synchronized(this@UmlEnvironment) {
                check(guest === session && session.isAlive) { "UML 已关闭" }
                renderer?.takeIf { it.isAlive } ?: launchRenderer(enableIcd)
            }
            val deadline = System.nanoTime() + 5_000_000_000L
            while (!gpuSocket.exists() && process.isAlive && System.nanoTime() < deadline) delay(25)
            if (!process.isAlive || !gpuSocket.exists()) {
                process.destroyForcibly()
                throw IOException("VirGL 渲染器启动失败")
            }
            synchronized(this@UmlEnvironment) {
                check(guest === session && session.isAlive && renderer === process) { "UML 已关闭" }
                if (mediaBridge == null) {
                    // Codec failure must not disable the graphics renderer.
                    mediaBridge = runCatching { UmlMediaBridge(mediaSocket, videoPlayer) }.getOrNull()
                }
                // Publish only after the current renderer is accepting clients.
                if (enableIcd) File(control, "desktop-vulkan").createNewFile()
                File(control, "virgl-ready").createNewFile()
            }
        }
    }

    private fun launchRenderer(enableIcd: Boolean): Process {
        val binary = File(context.applicationInfo.nativeLibraryDir, "libvirgl.so")
        File(control, "virgl-ready").delete()
        File(control, "desktop-vulkan").delete()
        gpuSocket.delete()
        gpuDriver = null
        presentation = null
        val process = ProcessBuilder(binary.path, "--use-egl-surfaceless", "--use-gles",
            "--socket-path", gpuSocket.path).directory(runtimeDir)
            .apply {
                if (BuildConfig.DEBUG) environment()["UML_VIDEO_STATS"] = "1"
                if (enableIcd) environment()["UML_ICD"] = "1"
                if (directDisplay) environment()["UML_DISPLAY_SOCKET"] =
                    File(context.cacheDir, "uml-display.sock").path
                environment()["LD_LIBRARY_PATH"] = context.applicationInfo.nativeLibraryDir
                if (nativeWayland) {
                    environment()["UML_WAYLAND"] = "1"
                    environment()["UML_VIDEO_SOCKET"] = File(runtimeDir, "textures.sock").path
                }
                else environment()["UMNETX_X11_PATH"] = File(context.applicationInfo.dataDir,
                    "share/xtmp/.X11-unix/X0").path
            }
            .redirectOutput(File("/dev/null")).start()
        renderer = process
        thread(isDaemon = true, name = "uml-virgl") {
            // Only consume renderer identity and presentation counters.
            runCatching {
                process.errorStream.bufferedReader().useLines { lines ->
                    for (line in lines) if (line.startsWith("UML-DISPLAY ")) {
                        val status = line.removePrefix("UML-DISPLAY ").take(80)
                        if (!status.startsWith("p95_us")) synchronized(this@UmlEnvironment) {
                            if (renderer === process) presentation = status
                        }
                        if (BuildConfig.DEBUG) android.util.Log.i("UmlDisplay", status)
                    } else if (line.startsWith("UML-GPU ")) {
                        synchronized(this@UmlEnvironment) {
                            if (renderer === process) gpuDriver = line.removePrefix("UML-GPU ").take(160)
                        }
                    }
                }
            }
        }
        return process
    }

    fun booted() = guest?.isAlive == true
    fun hasDockRendering() = File(control, "dock-render-v1").isFile
    fun hasCurrentGpuTools() = hasDockRendering() && hasDesktopGpu() && File(control, "wayland-gpu-gl43-va1").isFile
    fun hasGpuResize() = File(control, "wayland-gpu-resize-v1").isFile
    fun hasSessionTools() = File(control, "shell-v1").isFile && File(control, "browser-v1").isFile
    fun hasDesktopGpu() = File(control, "desktop-gpu-v1").isFile
    fun hasWaylandGpu() = File(control, "wayland-gpu-v7").isFile

    suspend fun offerWaylandGpu() {
        offerSessionTools()
        offerVirglTools()
    }

    suspend fun offerSessionTools() = offerTools("wayland-guest.tar")

    fun hasVirglTools() = File(control, "virgl-installed").isFile

    fun hasVulkanTools() = File(control, "virgl-icd-v5").isFile

    fun hasVirglDock() = File(control, "virgl-dock-v4").isFile

    // Existing disks keep their own init. Offer a manual, offline upgrade without
    // writing anything to the running ext4 filesystem from Android.
    suspend fun offerVirglTools() = offerTools("virgl-guest.tar")

    private suspend fun offerTools(name: String) = withContext(Dispatchers.IO) {
        val tmp = File.createTempFile("tools-", ".tmp", control)
        try {
            context.assets.open("generated/uml/$name").use { src ->
                tmp.outputStream().use { dst -> src.copyTo(dst) }
            }
            Os.rename(tmp.path, File(control, name).path)
        } finally {
            tmp.delete()
        }
    }

    fun running(): Boolean = active

    suspend fun cpuStatus(): UmlCpuStatus? = bootStatus()?.cpu

    suspend fun bootStatus(): UmlBootStatus? = withContext(Dispatchers.IO) {
        if (guest?.isAlive != true) return@withContext null
        try {
            umlLog.inputStream().use { UmlBootStatus.read(it) }
        } catch (_: IOException) {
            null
        }
    }

    @Synchronized fun guestExited(process: Process?) {
        if (guest !== process) return
        guest = null
        guestReady.complete(null)
        waypipe?.destroyForcibly()
        waypipe = null
        File(control, "wayland-ready").delete()
        renderer?.destroyForcibly()
        File(control, "virgl-ready").delete()
        File(control, "desktop-vulkan").delete()
        renderer = null
        gpuDriver = null
        networkProcess?.destroy()
        networkProcess = null
        cleanupSockets()
        boundPorts = null
        active = false
    }

    private fun expectedRootfsDigest(): String = context.assets.open("generated/uml/rootfs.sha256")
        .bufferedReader().use { it.readLine()?.trim()?.split(Regex("\\s+"))?.firstOrNull() }
        ?.takeIf { it.matches(Regex("[0-9a-f]{64}")) }
        ?: throw IOException("APK 缺少 UML 磁盘校验值")

    private fun cleanupSockets() {
        shells?.close()
        shells = null
        shellSocket.delete()
        requestObserver?.stopWatching()
        requestObserver = null
        wake?.close()
        wake = null
        wakeSocket.delete()
        mediaBridge?.close()
        mediaBridge = null
        mediaSocket.delete()
        waySocket.delete()
        gpuSocket.delete()
        File(runtimeDir, "net.sock").delete()
        File(runtimeDir, "uml.sock").delete()
    }

    private fun directory(file: File) {
        if (!file.isDirectory && !file.mkdirs() && !file.isDirectory) throw IOException("无法创建 UML 运行目录 ${file.name}")
    }

}
