package dev.warpterminal.mobile

import android.net.Uri
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.runInterruptible
import kotlinx.coroutines.withContext
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import java.io.File

internal class WineSessions(
    private val service: TerminalService,
    private val wine: WineRuntime,
    private val scope: CoroutineScope,
    private val changed: () -> Unit,
) {
    private val prefs = service.getSharedPreferences("wine", 0)
    private val library = WineLibrary(prefs)
    private var containers by mutableStateOf(WineContainers.load(prefs))
    val ids get() = containers.ids
    val selected get() = containers.selected
    var deleting by mutableStateOf<Int?>(null)
        private set
    var message by mutableStateOf<String?>(null)
        private set
    private val jobs = mutableStateMapOf<Int, Int>()
    private val stopping = mutableStateMapOf<Int, Boolean>()
    private val preparing = Mutex()
    private val devices = mutableStateMapOf<Int, Devices>()
    private val profiles = mutableStateMapOf<Int, WineProfile>()
    var officeReady by mutableStateOf(wine.office.installed())
        private set
    var officeProgress by mutableIntStateOf(-1)
        private set
    var officeStatus by mutableStateOf<String?>(null)
        private set
    var driverTask by mutableStateOf(false)
        private set
    var driverStatus by mutableStateOf<String?>(null)
        private set
    var driverRevision by mutableIntStateOf(0)
        private set
    var runnerTask by mutableStateOf<Pair<Int, WineRunner>?>(null)
        private set
    var runnerProgress by mutableIntStateOf(-1)
        private set
    var runnerResult by mutableStateOf<Pair<Int, String>?>(null)
        private set
    private val versions = mutableStateMapOf<Int, WineRunner>()
    private val detected = mutableMapOf<Int, WineRunner?>()
    var deploying by mutableStateOf<Int?>(null)
        private set
    var deploymentStatus by mutableStateOf<Pair<Int, String>?>(null)
        private set
    var snapshotTask by mutableStateOf<Pair<Int, SnapshotAction>?>(null)
        private set
    var snapshotResult by mutableStateOf<Pair<Int, String>?>(null)
        private set
    var snapshotRevision by mutableIntStateOf(0)
        private set
    var gpuReady by mutableStateOf(wine.gpuInstalled())
        private set
    var gpuProgress by mutableStateOf<Int?>(null)
        private set
    var addonTask by mutableStateOf<Pair<Int, WineAddon>?>(null)
        private set
    var addonProgress by mutableIntStateOf(0)
        private set
    var addonError by mutableStateOf<Pair<Pair<Int, WineAddon>, String>?>(null)
        private set
    var addonRevision by mutableIntStateOf(0)
        private set
    val running get() = deleting != null || jobs.isNotEmpty() || stopping.isNotEmpty() || gpuProgress != null || addonTask != null ||
        snapshotTask != null || officeProgress >= 0 || deploying != null || runnerTask != null || driverTask
    fun installing(id: Int) = deleting == id || addonTask?.first == id || snapshotTask?.first == id || deploying == id || runnerTask?.first == id
    fun isOffice(id: Int) = wine.isOffice(id)
    fun containerName(id: Int) = if (isOffice(id)) "Office 容器 $id" else "容器 $id"

    private fun detectedRunner(id: Int): WineRunner? {
        versions[id]?.let { return it }
        if (id !in detected) detected[id] = runCatching { wine.runnerFor(id) }.getOrNull()
        return detected[id]
    }

    fun runner(id: Int): WineRunner = detectedRunner(id) ?: when {
        isOffice(id) -> WineRunner.OFFICE
        !wine.hasPrefix(id) -> WineRunner.WINE_1123
        else -> WineRunner.WINLATOR
    }

    fun pendingRunner(id: Int): Boolean {
        val version = runner(id)
        return version != WineRunner.WINLATOR && (detectedRunner(id) == null || !wine.runners.installed(version))
    }

    fun changeRunner(id: Int, version: WineRunner, uri: Uri?) {
        if (id !in ids || runnerTask != null || installing(id) || running(id) || stopping(id)) return
        if (version == WineRunner.OFFICE && !isOffice(id)) return
        val state = WineState(profile(id), shortcutsFor(id))
        runnerTask = id to version
        runnerProgress = 0
        runnerResult = null
        message = null
        changed()
        scope.launch {
            try {
                withContext(Dispatchers.IO) {
                    if (!wine.runners.installed(version)) {
                        val open = uri?.let { { service.contentResolver.openInputStream(it) ?: error("无法读取运行时归档") } }
                        wine.installRunner(version, open) { runnerProgress = (it * 100).toInt() }
                    }
                    runnerProgress = 101
                    wine.snapshots.recover(id) { applyState(id, it) }
                    wine.switchRunner(id, version, state)
                }
                versions[id] = version
                if (state.profile.display == WineDisplay.WAYLAND && !wine.runners.wayland(version)) {
                    val config = state.profile.copy(display = WineDisplay.X11)
                    profiles[id] = config
                    prefs.edit().putString("profile-$id", config.encode()).apply()
                }
                runnerResult = id to "已启用 ${version.label}"
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                detected.remove(id)
                runnerResult = id to (e.localizedMessage ?: "运行时安装失败，请重试")
            } finally {
                runnerProgress = -1
                runnerTask = null
                snapshotRevision++
                changed()
            }
        }
    }

    fun installOffice(uri: Uri?) {
        if (officeProgress >= 0 || officeReady) return
        officeProgress = 0
        officeStatus = null
        changed()
        scope.launch {
            try {
                withContext(Dispatchers.IO) {
                    val open = uri?.let { { service.contentResolver.openInputStream(it) ?: error("无法读取 Wine4Office 归档") } }
                    wine.installOffice(open) { officeProgress = (it * 100).toInt() }
                }
                officeReady = wine.office.installed()
                officeStatus = "Wine4Office 已安装，可以新建专用容器"
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                officeStatus = e.localizedMessage ?: "安装失败，请重试"
            } finally {
                officeProgress = -1
                changed()
            }
        }
    }

    var importingOffice by mutableStateOf(false)
        private set
    var mediaRevision by mutableIntStateOf(0)
        private set

    fun importOffice(id: Int, uri: Uri) {
        if (id !in ids || !isOffice(id) || deploying != null || installing(id) || stopping(id) || running(id)) return
        deploying = id
        importingOffice = true
        deploymentStatus = id to "正在检查 Office ZIP"
        changed()
        scope.launch {
            try {
                val version = withContext(Dispatchers.IO) {
                    val stream = service.contentResolver.openInputStream(uri) ?: error("无法读取所选文件")
                    stream.use { OfficeZip.import(wine.home, it) { mb -> deploymentStatus = id to "正在导入 Office · $mb MiB" } }
                }
                mediaRevision++
                deploymentStatus = id to "已导入 Office $version，请选择产品和语言后安装"
            } catch (e: CancellationException) {
                throw e
            } catch (_: java.util.zip.ZipException) {
                deploymentStatus = id to "ZIP 损坏或格式不受支持，请重新选择完整离线包"
            } catch (e: Exception) {
                deploymentStatus = id to (e.localizedMessage ?: "离线包导入失败")
            } finally {
                importingOffice = false
                deploying = null
                changed()
            }
        }
    }

    fun deploy(id: Int, selection: OfficeSelection) {
        if (id !in ids || !isOffice(id) || deploying != null || installing(id) || stopping(id) || running(id)) return
        deploying = id
        deploymentStatus = id to "正在检查 Office 离线源"
        message = null
        changed()
        scope.launch {
            try {
                service.graphics.prepare()
                service.graphics.activate()
                withContext(Dispatchers.IO) {
                    wine.deployOffice(id, selection) { deploymentStatus = id to it }
                }
                deploymentStatus = id to "Office 安装完成，已检测到 Word、Excel 和 PowerPoint"
            } catch (e: CancellationException) {
                throw e
            } catch (_: LinkageError) {
                deploymentStatus = id to "无法加载 Wine 图形组件"
            } catch (e: Exception) {
                deploymentStatus = id to (e.localizedMessage ?: "Office 安装失败，请检查离线源和可用空间")
            } finally {
                deploying = null
                changed()
            }
        }
    }

    fun createOffice() {
        if (!canCreate || !officeReady) return
        val id = containers.last + 1
        officeProgress = 101
        officeStatus = null
        changed()
        scope.launch {
            try {
                withContext(Dispatchers.IO) { wine.container(id, createOffice = true) }
                select(containers.add())
                officeStatus = "已创建 Office 容器 $id，返回 Windows 应用后可安装离线 Office"
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                officeStatus = e.localizedMessage ?: "创建 Office 容器失败"
            } finally {
                officeProgress = -1
                changed()
            }
        }
    }

    private fun applyState(id: Int, state: WineState) {
        check(prefs.edit().putString("profile-$id", state.profile.encode())
            .putStringSet("programs-$id", state.programs.toSet()).commit()) { "无法写入快照设置" }
    }

    private var recovered = false
    suspend fun recoverSnapshots() {
        if (recovered) return
        for (id in library.pending()) {
            try {
                wine.deleteContainer(id) {}
                library.cleaned(id)
            } catch (e: CancellationException) {
                throw e
            } catch (_: Exception) {
                message = "容器 $id 的文件清理未完成，下次启动会重试"
            }
        }
        for (id in ids) wine.snapshots.recover(id) { applyState(id, it) }
        profiles.clear()
        detected.clear()
        versions.clear()
        shortcuts = shortcutsFor(selected)
        recovered = true
    }

    fun snapshot(id: Int, action: SnapshotAction, value: String) {
        if (id !in ids || snapshotTask != null || installing(id) || running(id) || stopping(id)) return
        if (pendingRunner(id)) return
        snapshotTask = id to action
        snapshotResult = null
        val state = WineState(profile(id), shortcutsFor(id))
        changed()
        scope.launch {
            try {
                withContext(Dispatchers.IO) {
                    wine.snapshots.recover(id) { applyState(id, it) }
                    wine.snapshot(id, action, value, state) { applyState(id, it) }
                }
                if (action == SnapshotAction.RESTORE && deploymentStatus?.first == id) deploymentStatus = null
                snapshotResult = id to if (action == SnapshotAction.RESTORE) "已恢复快照，并保留恢复前的备份" else "快照已${action.label}"
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                snapshotResult = id to (e.localizedMessage ?: "快照操作失败，请重试")
            } finally {
                profiles.remove(id)
                detected.remove(id)
                versions.remove(id)
                if (runnerResult?.first == id) runnerResult = null
                if (id == selected) shortcuts = shortcutsFor(id)
                snapshotTask = null
                snapshotRevision++
                addonRevision++
                changed()
            }
        }
    }

    fun changeAddon(id: Int, addon: WineAddon, remove: Boolean, uri: Uri?) {
        if (id !in ids || addonTask != null || installing(id) || running(id) || stopping(id)) return
        if (pendingRunner(id)) return
        addonTask = id to addon
        addonError = null
        addonProgress = 0
        changed()
        scope.launch {
            try {
                withContext(Dispatchers.IO) {
                    val open = uri?.let { { service.contentResolver.openInputStream(it) ?: error("无法读取扩展文件") } }
                    wine.changeAddon(id, addon, remove, open) { addonProgress = (it * 100).toInt() }
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                addonError = (id to addon) to (e.localizedMessage ?: "扩展安装失败，请重试")
            } finally {
                addonRevision++
                addonTask = null
                changed()
            }
        }
    }

    fun running(id: Int) = deploying == id || id in jobs || service.graphics.tabs.any { it.wineContainer == id && it.error == null }
    fun stopping(id: Int) = id in stopping
    var shortcuts by mutableStateOf(shortcutsFor(selected))
        private set
    private fun shortcutsFor(id: Int) = library.programs(id)
    var hidden by mutableStateOf(library.hidden(selected))
        private set

    fun addShortcut(id: Int, path: String) {
        if (id !in ids || installing(id) || stopping(id)) return
        val added = library.add(id, path)
        if (selected == id) {
            shortcuts = shortcutsFor(id)
            message = if (added) "已添加到程序坞" else "此应用已在程序坞中"
        }
    }

    fun removeShortcut(id: Int, key: String) {
        if (id != selected || installing(id)) return
        if (key in shortcuts) {
            library.remove(id, key)
            shortcuts = shortcutsFor(id)
        } else {
            hidden = hidden + key
            library.setHidden(id, hidden)
        }
        message = null
    }

    fun restoreShortcuts(id: Int) {
        if (id != selected || installing(id)) return
        hidden = emptySet()
        library.setHidden(id, hidden)
    }

    fun profile(id: Int) = profiles[id] ?: WineProfile.decode(prefs.getString("profile-$id", null))
    fun save(id: Int, profile: WineProfile) {
        if (id !in ids || installing(id) || running(id) || stopping(id) || (profile.gpu && !gpuReady)) return
        if (profile.display == WineDisplay.WAYLAND && !wine.runners.wayland(runner(id))) return
        profiles[id] = profile
        prefs.edit().putString("profile-$id", profile.encode()).apply()
        message = null
    }

    fun installDriver(type: WineDriver, hash: String, source: Uri) {
        if (driverTask) return
        driverTask = true
        driverStatus = "正在获取和校验 ${type.label}"
        changed()
        scope.launch {
            try {
                val build = withContext(Dispatchers.IO) {
                    if (source.scheme == "https") wine.drivers.download(type, hash, source.toString())
                    else {
                        require(source.scheme == "content")
                        wine.drivers.install(type, hash) {
                            service.contentResolver.openInputStream(source) ?: error("无法读取驱动")
                        }
                    }
                }
                driverRevision++
                driverStatus = "已安装 ${type.label} ${build.label}，请在版本列表中选择。"
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                driverStatus = e.localizedMessage ?: "驱动更新失败，请重试"
            } finally {
                driverTask = false
                changed()
            }
        }
    }

    fun installGpu(source: Uri?) {
        if (gpuProgress != null || gpuReady) return
        gpuProgress = 0
        message = null
        changed()
        scope.launch {
            try {
                wine.installGpu(source) { gpuProgress = (it * 100).toInt() }
                gpuReady = wine.gpuInstalled()
                check(gpuReady) { "GPU 组件不完整" }
                message = "GPU 组件已安装，可在容器设置中启用"
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                message = error.localizedMessage ?: "安装 GPU 组件失败，请重试"
            } finally {
                gpuProgress = null
                changed()
            }
        }
    }

    private inner class Devices(val container: File, profile: WineProfile) {
        val pad = if (profile.gamepad) WinePad(container) else null
        val audio = if (profile.sound) WineAudio(container) else null
        val ime = if (profile.chinese && profile.display == WineDisplay.X11) WineIme(wine, container, scope) else null
        fun close() { ime?.close(); audio?.close(); pad?.reset() }
    }

    fun input(id: Int) = devices[id]?.ime
    fun pad(id: Int) = devices[id]?.pad
    fun releaseIdle() {
        for (id in devices.keys.toList()) if (!running(id) && !stopping(id)) devices.remove(id)?.close()
    }
    fun dispose() {
        devices.values.forEach { it.close() }
        devices.clear()
    }

    private suspend fun start(id: Int, args: List<String>, directory: File?): Process = preparing.withLock {
        val config = profile(id)
        val active = devices[id] ?: withContext(Dispatchers.IO) {
            val container = wine.container(id)
            wine.configure(container, config)
            Devices(container, config)
        }.also { devices[id] = it }
        withContext(Dispatchers.IO) { wine.launch(active.container, args, directory) }
    }

    val canCreate get() = officeProgress < 0 && deleting == null
    fun create() {
        if (canCreate) select(containers.add())
    }

    fun choose(id: Int) {
        if (id in ids && deleting == null) select(containers.copy(selected = id))
    }

    private fun select(value: WineContainers) {
        value.write(prefs.edit()).apply()
        containers = value
        shortcuts = shortcutsFor(selected)
        hidden = library.hidden(selected)
        message = null
    }

    fun canDelete(id: Int) = id == selected && canCreate && !installing(id) && !running(id) && !stopping(id)

    fun delete(id: Int) {
        if (!canDelete(id)) return
        val remaining = containers.remove(id)
        deleting = id
        message = "正在删除容器 $id"
        changed()
        scope.launch {
            try {
                withContext(Dispatchers.IO) {
                    wine.deleteContainer(id) { library.retire(id, remaining) }
                    library.cleaned(id)
                }
                message = "已删除容器 $id，共享 D 盘已保留"
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                message = if (id in library.pending()) "容器 $id 已移除，下次启动会重试清理文件"
                    else e.localizedMessage ?: "删除容器失败"
            } finally {
                containers = WineContainers.load(prefs)
                if (id !in ids) {
                    devices.remove(id)?.close()
                    profiles.remove(id)
                    detected.remove(id)
                    versions.remove(id)
                    shortcuts = shortcutsFor(selected)
                    hidden = library.hidden(selected)
                }
                deleting = null
                changed()
            }
        }
    }

    fun shutdown(id: Int) {
        if (id !in ids || !running(id) || stopping(id) || deploying == id) return
        if (service.graphics.tabs.any { it.wineContainer == id && it.error == null }) {
            message = "请先保存文件并关闭容器 $id 的窗口"
            return
        }
        stopping[id] = true
        devices[id]?.ime?.stopHelper()
        message = "正在关闭容器 $id"
        changed()
        scope.launch {
            try {
                // Ask Wine to end the session, allowing background programs to veto shutdown.
                val container = withContext(Dispatchers.IO) { wine.container(id) }
                val code = runInterruptible(Dispatchers.IO) {
                    wine.run(container, listOf("C:\\windows\\system32\\wineboot.exe", "-e", "-s")).waitFor()
                }
                message = if (code == 0) null else "容器 $id 未能正常关闭（退出码 $code）"
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                message = error.localizedMessage ?: "容器 $id 关闭失败"
            } finally {
                stopping.remove(id)
                releaseIdle()
                changed()
            }
        }
    }

    fun launch(id: Int, name: String?, source: Uri?) {
        if (id !in ids || stopping(id) || installing(id)) return
        if (pendingRunner(id)) {
            message = "请先准备此容器的 Wine 运行时"
            return
        }
        jobs[id] = (jobs[id] ?: 0) + 1
        message = "正在启动容器 $id"
        changed()
        scope.launch {
            try {
                val imported = source?.let { FileExchange(service.contentResolver, wine.home).import(it).substringAfterLast('/') }
                val app = imported ?: name
                var directory: File? = null
                val args = when {
                    app == null -> listOf("C:\\windows\\system32\\notepad.exe")
                    app == WINECFG -> listOf("C:\\windows\\system32\\winecfg.exe")
                    app == TASK_MANAGER -> listOf("C:\\windows\\system32\\taskmgr.exe")
                    app.startsWith(OFFICE_LINK) && isOffice(id) -> {
                        val path = withContext(Dispatchers.IO) { wine.officePrograms(id)[app.removePrefix(OFFICE_LINK)] }
                        listOf(checkNotNull(path) { "未找到此 Office 应用" })
                    }
                    app == SEVEN_ZIP -> listOf("C:\\7-Zip\\7zFM.exe")
                    app == EXPLORER -> listOf("C:\\windows\\system32\\winefile.exe", "C:\\")
                    else -> {
                        val file = withContext(Dispatchers.IO) {
                            wine.files(id).executable(wineShortcutPath(app), allowMsi = true)
                        }
                        directory = file.file.parentFile
                        if (file.path.endsWith(".msi", true)) listOf("msiexec.exe", "/i", file.path)
                        else listOf(file.path)
                    }
                }
                if (imported != null) {
                    library.add(id, imported)
                    if (selected == id) shortcuts = shortcutsFor(id)
                }
                service.graphics.prepare()
                service.graphics.activate()
                val process = start(id, args, directory)
                message = null
                val version = runner(id)
                val recovery = if (version.customProton || version == WineRunner.OFFICE) launch {
                    val mode = if (version == WineRunner.OFFICE) WineBootstrap.OFFICE else WineBootstrap.PROTON
                    wine.recoverWineStartup(id, mode) {
                        process.isAlive && !stopping(id) && service.graphics.tabs.none { it.wineContainer == id && it.error == null }
                    }
                } else null
                val result = try { runInterruptible(Dispatchers.IO) { process.waitFor() } }
                finally {
                    recovery?.cancel()
                    if (process.isAlive) process.destroy()
                }
                if (result != 0) message = "容器 $id 启动失败（退出码 $result）"
            } catch (error: CancellationException) {
                throw error
            } catch (_: LinkageError) {
                message = "无法加载 Wine 图形组件"
            } catch (error: Exception) {
                message = error.localizedMessage ?: "Windows 应用启动失败"
            } finally {
                val remaining = jobs.getValue(id) - 1
                if (remaining == 0) jobs.remove(id) else jobs[id] = remaining
                releaseIdle()
                changed()
            }
        }
    }

    companion object {
        const val OFFICE_LINK = "office:"
        const val WINECFG = "winecfg"
        const val TASK_MANAGER = "任务管理器"
        const val SEVEN_ZIP = "7-Zip"
        const val EXPLORER = "资源管理器"
    }
}
