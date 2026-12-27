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
    val running get() = jobs.isNotEmpty() || stopping.isNotEmpty() || gpuProgress != null || addonTask != null
    fun installing(id: Int) = addonTask?.first == id
    fun changeAddon(id: Int, addon: WineAddon, remove: Boolean, uri: Uri?) {
        if (id !in 1..count || addonTask != null || running(id) || stopping(id)) return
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

    fun running(id: Int) = id in jobs || service.graphics.tabs.any { it.wineContainer == id && it.error == null }
    fun stopping(id: Int) = id in stopping
    var shortcuts by mutableStateOf(shortcutsFor(selected))
        private set
    private fun shortcutsFor(id: Int) = prefs.getStringSet("programs-$id", emptySet()).orEmpty().sorted()

    fun profile(id: Int) = profiles[id] ?: WineProfile.decode(prefs.getString("profile-$id", null))
    fun save(id: Int, profile: WineProfile) {
        if (id !in 1..count || running(id) || stopping(id) || (profile.gpu && !gpuReady)) return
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

    fun choose(id: Int) {
        if (id !in 1..count + 1) return
        if (id == count + 1) {
            count = id
            prefs.edit().putInt("count", count).apply()
        }
        selected = id
        prefs.edit().putInt("selected", id).apply()
        shortcuts = shortcutsFor(id)
        message = null
    }

    fun shutdown(id: Int) {
        if (id !in 1..count || !running(id) || stopping(id)) return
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
        const val SEVEN_ZIP = "7-Zip"
        const val EXPLORER = "资源管理器"
    }
}
