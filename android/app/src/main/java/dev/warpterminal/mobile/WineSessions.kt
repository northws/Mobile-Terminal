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
    var count by mutableIntStateOf(prefs.getInt("count", 1))
        private set
    var selected by mutableIntStateOf(prefs.getInt("selected", 1).coerceIn(1, count))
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
    val running get() = jobs.isNotEmpty() || stopping.isNotEmpty() || gpuProgress != null || addonTask != null ||
        snapshotTask != null || officeProgress >= 0 || deploying != null
    fun installing(id: Int) = addonTask?.first == id || snapshotTask?.first == id || deploying == id
    fun isOffice(id: Int) = wine.isOffice(id)
    fun containerName(id: Int) = if (isOffice(id)) "Office 容器 $id" else "容器 $id"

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

    fun deploy(id: Int, selection: OfficeSelection) {
        if (id !in 1..count || !isOffice(id) || deploying != null || installing(id) || stopping(id) || running(id)) return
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
                deploymentStatus = id to "Office 安装已完成，已检测到 Word 和 Excel"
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
        if (officeProgress >= 0 || !officeReady) return
        val id = count + 1
        officeProgress = 101
        officeStatus = null
        changed()
        scope.launch {
            try {
                withContext(Dispatchers.IO) { wine.container(id, createOffice = true) }
                selectNew(id)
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
    fun recoverSnapshots() {
        if (recovered) return
        for (id in 1..count) wine.snapshots.recover(id) { applyState(id, it) }
        profiles.clear()
        shortcuts = shortcutsFor(selected)
        recovered = true
    }

    fun snapshot(id: Int, action: SnapshotAction, value: String) {
        if (id !in 1..count || snapshotTask != null || installing(id) || running(id) || stopping(id)) return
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
                if (id == selected) shortcuts = shortcutsFor(id)
                snapshotTask = null
                snapshotRevision++
                addonRevision++
                changed()
            }
        }
    }

    fun changeAddon(id: Int, addon: WineAddon, remove: Boolean, uri: Uri?) {
        if (id !in 1..count || addonTask != null || installing(id) || running(id) || stopping(id)) return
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
    private fun shortcutsFor(id: Int) = prefs.getStringSet("programs-$id", emptySet()).orEmpty().sorted()

    fun profile(id: Int) = profiles[id] ?: WineProfile.decode(prefs.getString("profile-$id", null))
    fun save(id: Int, profile: WineProfile) {
        if (id !in 1..count || installing(id) || running(id) || stopping(id) || (profile.gpu && !gpuReady)) return
        if (isOffice(id) && (profile.gpu || profile.display != WineDisplay.X11)) return
        profiles[id] = profile
        prefs.edit().putString("profile-$id", profile.encode()).apply()
        message = null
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

    private suspend fun start(id: Int, args: List<String>): Process = preparing.withLock {
        val config = profile(id)
        val active = devices[id] ?: withContext(Dispatchers.IO) {
            val container = wine.container(id)
            wine.configure(container, config)
            Devices(container, config)
        }.also { devices[id] = it }
        withContext(Dispatchers.IO) { wine.launch(active.container, args) }
    }

    private fun selectNew(id: Int) {
        count = id
        prefs.edit().putInt("count", count).apply()
        choose(id)
    }

    fun choose(id: Int) {
        if (id !in 1..count + 1) return
        if (id == count + 1) {
            if (officeProgress < 0) selectNew(id)
            return
        }
        selected = id
        prefs.edit().putInt("selected", id).apply()
        shortcuts = shortcutsFor(id)
        message = null
    }

    fun shutdown(id: Int) {
        if (id !in 1..count || !running(id) || stopping(id) || deploying == id) return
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
        if (id !in 1..count || stopping(id) || installing(id)) return
        jobs[id] = (jobs[id] ?: 0) + 1
        message = "正在启动容器 $id"
        changed()
        scope.launch {
            try {
                val imported = source?.let { FileExchange(service.contentResolver, wine.home).import(it).substringAfterLast('/') }
                val app = imported ?: name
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
                        validateFileComponent(app)
                        val path = "D:\\Downloads\\$app"
                        when (app.substringAfterLast('.').lowercase()) {
                            "msi" -> listOf("msiexec.exe", "/i", path)
                            "exe" -> listOf(path)
                            else -> error("请选择 EXE 或 MSI 文件")
                        }
                    }
                }
                if (imported != null) {
                    prefs.edit().putStringSet("programs-$id", shortcutsFor(id).toSet() + imported).apply()
                    if (selected == id) shortcuts = shortcutsFor(id)
                }
                service.graphics.prepare()
                service.graphics.activate()
                val process = start(id, args)
                message = null
                val result = try { runInterruptible(Dispatchers.IO) { process.waitFor() } }
                    finally { if (process.isAlive) process.destroy() }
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
