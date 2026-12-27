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
    val running get() = jobs.isNotEmpty() || stopping.isNotEmpty()
    fun running(id: Int) = id in jobs || service.graphics.tabs.any { it.wineContainer == id && it.error == null }
    fun stopping(id: Int) = id in stopping
    var shortcuts by mutableStateOf(shortcutsFor(selected))
        private set
    private fun shortcutsFor(id: Int) = prefs.getStringSet("programs-$id", emptySet()).orEmpty().sorted()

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
                changed()
            }
        }
    }

    fun launch(id: Int, name: String?, source: Uri?) {
        if (id !in 1..count || stopping(id)) return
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
                val process = withContext(Dispatchers.IO) { wine.launch(wine.container(id), args) }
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
                changed()
            }
        }
    }

    companion object {
        const val SEVEN_ZIP = "7-Zip"
        const val EXPLORER = "资源管理器"
    }
}
