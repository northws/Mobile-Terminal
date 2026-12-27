package dev.warpterminal.mobile

import android.app.ActivityManager
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.os.Binder
import android.os.IBinder
import android.widget.Toast
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.termux.terminal.KeyHandler
import com.termux.terminal.TerminalEmulator
import com.termux.terminal.TerminalOutput
import com.termux.terminal.TerminalSession
import com.termux.terminal.TerminalSessionClient
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.IOException
import java.util.concurrent.TimeUnit
import java.util.UUID
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import java.io.ByteArrayOutputStream
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject

internal sealed interface Installation {
    data object Absent : Installation
    data class Working(val message: String, val percent: Float?) : Installation
    data class Failed(val message: String) : Installation
    data object Ready : Installation
}

internal data class TerminalApp(val name: String, val command: String) {
    // Resolve inside the interactive shell so a user installation always wins over Desktop's bundled CLI.
    val startupCommand get() = if (this == OpenCode) {
        "if command -v opencode >/dev/null; then opencode; " +
            "elif [[ -x /opt/OpenCode/resources/opencode-cli ]]; then /opt/OpenCode/resources/opencode-cli; " +
            "else printf '%s\\n' '未找到 OpenCode，请先在 Debian 安装 OpenCode CLI 或 Desktop。' >&2; (exit 127); fi"
    } else command

    companion object {
        val OpenCode = TerminalApp("OpenCode", "opencode")
        val Vim = TerminalApp("Vim", "vim")
    }
}

internal data class TerminalAppTab(val id: Int, val title: String, val session: TerminalTab)

class TerminalService : Service() {
    internal inner class LocalBinder : Binder() {
        val service get() = this@TerminalService
    }

    private val binder = LocalBinder()
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    internal val linux by lazy { LinuxEnvironment(this) }
    internal val umlPlayer = UmlVideoPlayer()
    internal val uml by lazy { UmlEnvironment(this, umlPlayer) }
    internal val umlRunning get() = backendChoice == LinuxBackendChoice.UML && uml.running()
    internal var backendChoice by mutableStateOf<LinuxBackendChoice?>(null)
        private set
    internal val wine by lazy { WineRuntime(this) }
    internal val runtime: RuntimeEnvironment
        get() = when (backendChoice) {
            LinuxBackendChoice.TAWCROOT -> linux
            LinuxBackendChoice.UML -> uml
            LinuxBackendChoice.WINE -> wine
            null -> throw IllegalStateException("Choose a runtime before starting a session")
        }
    internal var backendSwitchError by mutableStateOf<String?>(null)
        private set
    internal var pendingBackend by mutableStateOf<LinuxBackendChoice?>(null)
        private set
    internal var umlNotice by mutableStateOf<String?>(null)
        private set
    internal var shutdownState by mutableStateOf(UmlShutdown.IDLE)
        private set
    private var shutdownConsole: TerminalTab? = null
    private var shutdownWatcher: Job? = null
    internal val tabs = mutableStateListOf<TerminalTab>()
    internal val terminalAppTabs = mutableStateListOf<TerminalAppTab>()
    internal val wineSessions by lazy { WineSessions(this, wine, scope, ::sessionEnded) }
    internal val graphics by lazy {
        GraphicsSessions(this, linux, scope, { nextId++ }, {
            selectTab(it)
            interrupted = false
        }, ::graphicsChanged).apply {
            wineOwner = { pid ->
                wine.windowOwner(pid) ?: if (backendChoice == LinuxBackendChoice.WINE) 0 else null
            }
        }
    }
    private val retiring = mutableSetOf<TerminalTab>()
    internal var installation by mutableStateOf<Installation>(Installation.Absent)
        private set
    internal var installingSudo by mutableStateOf(false)
        private set
    internal var needsSudo by mutableStateOf(false)
        private set
    internal var sudoInstallError by mutableStateOf<String?>(null)
        private set
    private var triedSudoUpgrade = false
    internal var selected by mutableIntStateOf(0)
        private set
    internal var dockOpen by mutableStateOf(true)
        private set
    internal var settingsOpen by mutableStateOf(false)
    internal var interrupted by mutableStateOf(false)
        private set
    private var nextId = 1
    private val recentTabs = mutableListOf<Int>()
    private val windowKeys = mutableStateMapOf<Int, String>()
    private val windowTasks = mutableStateMapOf<Int, Int>()
    private val preferences by lazy { getSharedPreferences("terminal", MODE_PRIVATE) }

    private lateinit var startup: kotlinx.coroutines.Job
    internal suspend fun awaitInitialCheck() = startup.join()

    override fun onCreate() {
        super.onCreate()
        interrupted = preferences.getBoolean("had_sessions", false)
        backendChoice = LinuxBackendChoice.entries.firstOrNull {
            it.name == preferences.getString("backend", null)
        }
        installation = Installation.Working("正在检查运行环境", null)
        startup = scope.launch {
            val saved = backendChoice
            val (choice, ready, sudo) = withContext(Dispatchers.IO) {
                val selected = saved ?: LinuxBackendChoice.TAWCROOT.takeIf { linux.installed() }
                val present = when (selected) {
                    LinuxBackendChoice.TAWCROOT -> linux.installed()
                    LinuxBackendChoice.UML -> uml.installed()
                    LinuxBackendChoice.WINE -> wine.installed()
                    null -> false
                }
                Triple(selected, present, present && selected == LinuxBackendChoice.TAWCROOT && !linux.sudoInstalled())
            }
            backendChoice = choice
            if (choice != saved) preferences.edit().putString("backend", choice?.name).apply()
            needsSudo = sudo
            installation = if (ready) Installation.Ready else Installation.Absent
            prepareWineIfInstalled()?.join()
        }
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel(CHANNEL, "Linux 终端", NotificationManager.IMPORTANCE_LOW),
        )
    }

    override fun onBind(intent: Intent): IBinder = binder

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        startForeground(1, notification())
        scope.launch {
            startup.join()
            dispatchStart(intent)
        }
        return START_NOT_STICKY
    }

    private fun prepareWineIfInstalled(): kotlinx.coroutines.Job? {
        if (installation != Installation.Ready || backendChoice != LinuxBackendChoice.WINE) return null
        installation = Installation.Working("正在检查 Wine 扩展", null)
        return scope.launch {
            try {
                withContext(Dispatchers.IO) {
                    wineSessions.recoverSnapshots()
                    wine.prepareDefaults { installation = Installation.Working("正在准备 cjkfonts、Mono 和 Gecko", it) }
                }
                installation = Installation.Ready
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                installation = Installation.Failed(e.localizedMessage ?: "请重试安装 Wine 默认扩展")
            } finally { finishIfIdle() }
        }
    }

    private fun dispatchStart(intent: Intent?) {
        val action = intent?.action
        when (action) {
            INSTALL -> install(intent.data)
            WINE_RUNNER -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                val runner = WineRunner.entries.firstOrNull { it.name == intent.getStringExtra(APP_ID) } ?: return
                wineSessions.changeRunner(intent.getIntExtra(WINE_ID, 0), runner, intent.data)
            }
            IMPORT_OFFICE -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                intent.data?.let { wineSessions.importOffice(intent.getIntExtra(WINE_ID, 0), it) }
            }
            DEPLOY_OFFICE -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                val edition = OfficeEdition.entries.firstOrNull { it.product == intent.getStringExtra(APP_ID) } ?: return
                wineSessions.deploy(intent.getIntExtra(WINE_ID, 0), OfficeSelection(
                    intent.getStringExtra(APP_FILE).orEmpty(), intent.getStringExtra(OFFICE_SOURCE).orEmpty(),
                    intent.getStringExtra(OFFICE_VERSION).orEmpty(), intent.getStringExtra(OFFICE_LANGUAGE).orEmpty(), edition))
            }
            WINE_OFFICE -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                if (intent.getBooleanExtra(CREATE_OFFICE, false)) wineSessions.createOffice()
                else wineSessions.installOffice(intent.data)
            }
            WINE_DELETE -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                wineSessions.delete(intent.getIntExtra(WINE_ID, 0))
            }
            WINE_SNAPSHOT -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                val id = intent.getIntExtra(WINE_ID, 0)
                SnapshotAction.entries.firstOrNull { it.name == intent.getStringExtra(APP_ID) }?.let {
                    wineSessions.snapshot(id, it, intent.getStringExtra(APP_NAME).orEmpty())
                }
            }
            WINE_ADDON -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                WineAddon.entries.firstOrNull { it.verb == intent.getStringExtra(APP_ID) }?.let {
                    wineSessions.changeAddon(intent.getIntExtra(WINE_ID, 0), it,
                        intent.getBooleanExtra(REMOVE_ADDON, false), intent.data)
                }
            }
            WINE_DRIVER -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                val type = WineDriver.entries.firstOrNull { it.name == intent.getStringExtra(APP_ID) } ?: return
                wineSessions.installDriver(type, intent.getStringExtra(DRIVER_HASH).orEmpty(), intent.data ?: return)
            }
            WINE_GPU -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                wineSessions.installGpu(intent.data)
            }
            WINE_APP -> if (backendChoice == LinuxBackendChoice.WINE && installation == Installation.Ready) {
                wineSessions.launch(intent.getIntExtra(WINE_ID, 1), intent.getStringExtra(APP_FILE), intent.data)
            }
            SHUTDOWN_UML -> shutdownUml()
            START_DOCKER -> requestUml(UmlAction.DOCKER)
            UML_APP -> UmlAction.entries.firstOrNull { it.name == intent.getStringExtra(APP_ID) &&
                it != UmlAction.SHUTDOWN }?.let { action ->
                val key = intent.getStringExtra(UML_DESKTOP_KEY)
                if (action != UmlAction.DESKTOP || (key != null && umlDesktopKey.matches(key))) requestUml(action, key)
            }
            INSTALL_SUDO -> installSudo()
            ADD_TAB -> addTab()
            ADD_TERMINAL_APP -> {
                val name = intent.getStringExtra(APP_NAME)?.takeIf { it.isNotBlank() }
                val command = intent.getStringExtra(APP_COMMAND)?.takeIf { it.isNotBlank() }
                if (name != null && command != null) addTab(TerminalApp(name, command))
            }
            INSTALL_GRAPHICS -> if (backendChoice == LinuxBackendChoice.TAWCROOT && installation == Installation.Ready) graphics.installDesktopApps()
            ADD_GRAPHICS, ADD_COMPATIBLE_CHROMIUM -> if (installation == Installation.Ready) {
                val id = intent.getStringExtra(APP_ID)
                val name = intent.getStringExtra(APP_NAME)
                if (id != null && name != null) {
                    val app = LinuxApp(id, name, intent.getStringExtra(APP_FILE))
                    val rendering = ChromiumRendering.entries.firstOrNull {
                        it.name == intent.getStringExtra(CHROMIUM_RENDERING)
                    } ?: ChromiumRendering.AUTOMATIC
                    launchGraphics(app, chromiumCompatibility = intent.action == ADD_COMPATIBLE_CHROMIUM,
                        rendering = rendering)
                }
            }
        }
        finishIfIdle()
    }

    private fun install(offline: android.net.Uri?) {
        if (backendChoice == null || installation is Installation.Working || installation == Installation.Ready) return
        installation = Installation.Working("正在准备运行环境", null)
        scope.launch {
            try {
                val progress: (String, Float?) -> Unit = { message, percent ->
                    installation = Installation.Working(message, percent)
                }
                if (backendChoice == LinuxBackendChoice.WINE) {
                    wine.installFrom(offline, progress)
                    withContext(Dispatchers.IO) { wineSessions.recoverSnapshots() }
                }
                else runtime.install(progress)
                installation = Installation.Ready
                needsSudo = backendChoice == LinuxBackendChoice.TAWCROOT && !linux.sudoInstalled()
                openDock()
                finishIfIdle()
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                installation = Installation.Failed(error.localizedMessage ?: "安装失败")
                finishIfIdle()
            }
        }
    }

    private fun installSudo() {
        if (backendChoice != LinuxBackendChoice.TAWCROOT || installation != Installation.Ready ||
            !needsSudo || installingSudo
        ) return
        triedSudoUpgrade = true
        installingSudo = true
        sudoInstallError = null
        scope.launch {
            try {
                linux.installSudo()
                needsSudo = false
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                sudoInstallError = error.localizedMessage ?: "安装 sudo 失败"
            } finally {
                installingSudo = false
                finishIfIdle()
            }
        }
    }

    private fun upgradeSudoIfOnline() {
        if (backendChoice == LinuxBackendChoice.TAWCROOT && needsSudo && !triedSudoUpgrade && linux.online()) {
            installSudo()
        }
    }

    internal fun chooseBackend(choice: LinuxBackendChoice, resources: UmlResources) {
        if (backendChoice != null) return
        if (choice == LinuxBackendChoice.UML) {
            if (!umlSupported()) return
            uml.setResourcesWhileStopped(resources)
        }
        backendChoice = choice
        preferences.edit().putString("backend", choice.name).apply()
        installation = if (runtime.installed()) Installation.Ready else Installation.Absent
        prepareWineIfInstalled()
        needsSudo = choice == LinuxBackendChoice.TAWCROOT && !linux.sudoInstalled()
        backendSwitchError = null
    }

    internal fun closeAndSwitch(choice: LinuxBackendChoice) {
        if (graphics.linuxCount > 0 || tabs.any { !it.rawConsole && !it.exited && !it.ready }) {
            backendSwitchError = "请先保存文件、关闭图形窗口并结束正在运行的终端程序。"
            return
        }
        if (pendingBackend != null) return
        pendingBackend = choice
        if (uml.running()) {
            shutdownUml()
        } else {
            tabs.toList().filter { !it.exited }.forEach(::closeTab)
        }
        finishSwitchIfIdle()
    }

    internal fun cancelSwitch() { pendingBackend = null }

    private fun finishSwitchIfIdle() {
        val target = pendingBackend ?: return
        if (uml.running() || tabs.any { !it.exited } || retiring.any { !it.exited } || graphics.linuxCount > 0) return
        pendingBackend = null
        if (tabs.any { it.mainConsole && it.error != null }) {
            backendSwitchError = "UML 异常退出，请查看控制台后再切换。"
            return
        }
        switchBackend(target)
    }

    internal fun switchBackend(choice: LinuxBackendChoice) {
        if (backendChoice == choice || pendingBackend != null) return
        val activeTabs = tabs.any { !it.exited } || retiring.any { !it.exited }
        if (installingSudo || installation is Installation.Working || graphics.installStatus != null ||
            graphics.acceleration.running != null) {
            backendSwitchError = "请等待安装或图形检测完成。"
            return
        }
        if (activeTabs || graphics.linuxCount > 0 || uml.running()) {
            backendSwitchError = "请先正常关闭当前 Linux 会话和图形窗口，再切换环境。"
            return
        }
        if (choice == LinuxBackendChoice.UML && !umlSupported()) return
        if (choice != LinuxBackendChoice.UML && !graphics.restoreTawcDisplay()) {
            backendSwitchError = "请等待图形服务准备完成再切换环境。"
            return
        }
        tabs.clear()
        terminalAppTabs.clear()
        graphics.tabs.filter { it.error != null }.forEach(graphics::close)
        sudoInstallError = null
        triedSudoUpgrade = false
        backendChoice = choice
        preferences.edit().putString("backend", choice.name).apply()
        installation = if (runtime.installed()) Installation.Ready else Installation.Absent
        prepareWineIfInstalled()
        needsSudo = choice == LinuxBackendChoice.TAWCROOT && !linux.sudoInstalled()
        backendSwitchError = null
        restoreSelection()
        openDock()
    }

    private fun requestUml(action: UmlAction, desktopKey: String? = null) {
        if (backendChoice != LinuxBackendChoice.UML || installation != Installation.Ready || shutdownState.pending) return
        val window = action != UmlAction.DOCKER
        val native = uml.nativeWayland && window
        val rendering = if (action.dockModes.isEmpty()) DockRendering.DEFAULT
            else graphics.launchPreferences.dockMode(action, desktopKey)
        if (!rendering.available(native, uml.vulkanIcd)) {
            umlNotice = if (!native) "请在图形与显示中选择 Wayland，或长按图标恢复默认。"
                else "请开启客体 Vulkan ICD，或长按图标选择其他渲染方式。"
            return
        }
        val id = tabs.firstOrNull { it.mainConsole && !it.exited }?.id ?: addTab() ?: return
        scope.launch {
            try {
                if (window) {
                    graphics.prepare(enableX11 = !native || wineSessions.running || graphics.activeCount > graphics.linuxCount)
                    graphics.activate()
                }
                if (tabs.none { it.id == id && !it.exited }) return@launch
                val gpuBrowser = action == UmlAction.CHROMIUMGPU
                val session = awaitGuest(id) ?: return@launch
                if (native) uml.startWayland()
                val hint = if (native && action == UmlAction.DESKTOP) uml.renderingHint(desktopKey)
                    else DesktopRendering.DEFAULT
                if (hint == DesktopRendering.BLOCKED && rendering != DockRendering.DEFAULT) {
                    umlNotice = "此启动项不支持覆盖渲染方式，请长按图标恢复默认。"
                    return@launch
                }
                // An ordinary desktop launch must still work on older disks
                // and on devices where the optional renderer cannot start.
                if (rendering != DockRendering.DEFAULT) {
                    if (!withContext(Dispatchers.IO) { uml.hasDockRendering() }) {
                        uml.offerWaylandGpu()
                        umlNotice = "请离线更新 Wayland 和 GPU 工具并重启 UML，或长按图标恢复默认。"
                        return@launch
                    }
                    if (rendering != DockRendering.SOFTWARE) uml.startVirgl()
                } else if (action == UmlAction.DESKTOP && hint == DesktopRendering.DEFAULT &&
                    withContext(Dispatchers.IO) { uml.hasDesktopGpu() }) {
                    try {
                        uml.startVirgl()
                    } catch (cancel: CancellationException) {
                        throw cancel
                    } catch (_: java.io.IOException) {
                        umlNotice = "GPU 服务不可用，将使用软件渲染。"
                    }
                }
                if (action == UmlAction.VIRGL || (gpuBrowser && rendering == DockRendering.DEFAULT)) {
                    if (native && !withContext(Dispatchers.IO) { uml.hasWaylandGpu() }) {
                        uml.offerWaylandGpu()
                        umlNotice = "请按构建说明离线更新 Wayland 和 GPU 工具，关机后重试。"
                        return@launch
                    }
                    uml.startVirgl()
                    for (attempt in 1..200) {
                        if (withContext(Dispatchers.IO) { uml.hasVirglTools() }) break
                        if (!uml.booted()) return@launch
                        delay(100)
                    }
                    val (dock, tools, current) = withContext(Dispatchers.IO) {
                        Triple(uml.hasVirglDock(), !uml.vulkanIcd || uml.hasVulkanTools(), uml.hasCurrentGpuTools())
                    }
                    if (!dock || !tools) {
                        uml.offerVirglTools()
                        umlNotice = "旧磁盘可按构建说明离线升级 GPU 工具。"
                        if ((gpuBrowser && !dock) || !withContext(Dispatchers.IO) { uml.hasVirglTools() }) return@launch
                    } else if (native && !current) {
                        // Existing guests can keep using their original WSI and VirGL protocol.
                        uml.offerWaylandGpu()
                        umlNotice = "已提供离线升级包，更新 GPU 工具和启动脚本后可启用桌面应用加速。"
                    } else if (native && !withContext(Dispatchers.IO) { uml.hasGpuResize() }) {
                        if (action == UmlAction.VIRGL) {
                            uml.offerWaylandGpu()
                            umlNotice = "已提供离线升级包。更新 GPU 工具和启动脚本后，重启 UML 以修复窗口缩放。"
                        } else {
                            umlNotice = "旧版 GPU 工具可能导致窗口缩放后画面不全。点击「VirGL 加速」获取离线升级包。"
                        }
                    } else if (action == UmlAction.VIRGL && !withContext(Dispatchers.IO) { uml.hasSessionTools() }) {
                        uml.offerSessionTools()
                        umlNotice = "已提供新版 Wayland 工具。请离线更新启动脚本和工具，启用多 Bash 和浏览器跳转。"
                    } else if (action == UmlAction.VIRGL) {
                        umlNotice = "VirGL 已启动"
                    }
                    if (action == UmlAction.VIRGL) return@launch
                }
                if (shutdownState.pending || tabs.none { it.id == id && !it.exited }) return@launch
                withContext(Dispatchers.IO) { uml.request(action, desktopKey, session, rendering) }
                if (action == UmlAction.DOCKER) umlNotice = "已请求启动 Docker，请在控制台查看结果。"
            } catch (cancel: CancellationException) {
                throw cancel
            } catch (error: Exception) {
                umlNotice = error.localizedMessage ?: "UML 请求失败"
            } catch (_: LinkageError) {
                umlNotice = "无法加载图形组件"
            }
        }
    }

    internal fun clearUmlNotice() { umlNotice = null }

    // The IO worker clears stale request files before publishing its process.
    // Never deliver an old tab's operation to a replacement guest.
    private suspend fun awaitGuest(id: Int): Process? {
        if (tabs.none { it.id == id && !it.exited } || !uml.running()) return null
        val session = withTimeoutOrNull(45_000) { uml.awaitGuest() }
            ?: if (uml.running() && tabs.any { it.id == id && !it.exited }) throw IOException("等待 UML 启动超时") else return null
        return session.takeIf { uml.liveGuest() === it && tabs.any { tab -> tab.id == id && !tab.exited } }
    }

    private fun shutdownUml() {
        if (!umlRunning || shutdownState.pending) return
        if (graphics.linuxCount > 0) {
            pendingBackend = null
            Toast.makeText(this, UML_CLOSE_WINDOWS, Toast.LENGTH_LONG).show()
            return
        }
        val console = tabs.firstOrNull { it.mainConsole && !it.exited } ?: run {
            shutdownFailed(UmlShutdown.UNAVAILABLE)
            return
        }
        shutdownConsole = console
        shutdownState = UmlShutdown.REQUESTING
        updateNotification()
        shutdownWatcher = scope.launch {
            try {
                val session = awaitGuest(console.id) ?: throw IOException()
                if (graphics.linuxCount > 0) return@launch shutdownFailed(UmlShutdown.WINDOWS)
                val accepted = withContext(Dispatchers.IO) { uml.requestShutdown(session) }
                if (shutdownConsole !== console) return@launch
                if (!accepted) return@launch shutdownFailed(UmlShutdown.NOT_RECEIVED)
                shutdownState = UmlShutdown.STOPPING
                updateNotification()
                delay(120_000)
                if (shutdownConsole === console) shutdownFailed(UmlShutdown.TIMEOUT)
            } catch (cancel: CancellationException) {
                throw cancel
            } catch (_: Exception) {
                if (shutdownConsole === console) shutdownFailed(UmlShutdown.UNAVAILABLE)
            }
        }
    }

    private fun shutdownFailed(reason: UmlShutdown) {
        shutdownConsole = null
        pendingBackend = null
        shutdownState = reason
        Toast.makeText(this, reason.message, Toast.LENGTH_LONG).show()
        if (umlRunning) updateNotification()
    }

    internal fun launchGraphics(app: LinuxApp, chromiumCompatibility: Boolean, rendering: ChromiumRendering,
        reusePending: Boolean = true): Int? {
        if (backendChoice != LinuxBackendChoice.TAWCROOT || pendingBackend != null) return null
        upgradeSudoIfOnline()
        return graphics.launchApp(app, chromiumCompatibility, rendering, reusePending)
    }

    internal fun addTab(app: TerminalApp? = null, directory: String = DEBIAN_HOME): Int? {
        if (backendChoice == null || pendingBackend != null || shutdownState.pending || installation != Installation.Ready) return null
        val shell = runtime as? LinuxRuntime ?: return null
        val extraShell = backendChoice == LinuxBackendChoice.UML && uml.running()
        if (extraShell && (app != null || tabs.none { it.mainConsole && !it.exited })) return null
        if (backendChoice == LinuxBackendChoice.UML && !extraShell) {
            if (app != null) return null
            tabs.removeAll { it.rawConsole && it.exited }
            restoreSelection()
            if (tabs.size >= MAX_TABS) return null
            try {
                shutdownState = UmlShutdown.IDLE
                uml.beginSession()
            } catch (error: Exception) {
                umlNotice = error.localizedMessage ?: "无法准备 UML 控制台"
                return null
            }
        }
        if (tabs.size >= MAX_TABS) return null
        upgradeSudoIfOnline()
        val tab = TerminalTab(nextId++, shell, scope, app, ::terminalAppChanged, directory, extraShell, ::sessionEnded)
        tabs.add(tab)
        selectTab(tab.id)
        interrupted = false
        recordActive()
        if (tab.rawConsole) {
            tab.start()
            updateNotification()
            return tab.id
        }
        val earlyShell = app == null && graphics.displayReady
        if (earlyShell) tab.start()
        scope.launch {
            if (backendChoice == LinuxBackendChoice.TAWCROOT) {
                try {
                    graphics.prepare()
                } catch (error: CancellationException) {
                    throw error
                } catch (error: Exception) {
                    android.util.Log.w("WarpGraphics", "Unable to prepare the local display", error)
                } catch (error: LinkageError) {
                    android.util.Log.w("WarpGraphics", "Unable to load the compositor", error)
                }
            }
            if (tab in tabs) {
                if (!earlyShell) tab.start()
                if (backendChoice == LinuxBackendChoice.TAWCROOT) graphics.detectGraphics(includeChromium = false)
            } else if (!earlyShell) {
                retiring.remove(tab)
                tab.terminate()
                sessionEnded()
            }
        }
        updateNotification()
        return tab.id
    }

    internal fun closeTab(tab: TerminalTab) {
        if (tab.mainConsole && uml.running()) {
            selected = 0
            dockOpen = true
            settingsOpen = false
            return
        }
        if (!tabs.remove(tab)) return
        terminalAppTabs.removeAll { it.session == tab }
        retiring.add(tab)
        tab.close()
        restoreSelection()
        sessionEnded()
    }

    internal fun openDock() {
        dockOpen = true
        settingsOpen = false
    }

    internal fun selectTab(id: Int) {
        if (graphics.tabs.any { it.id == id && !visible(it) }) return
        recentTabs.remove(id)
        recentTabs.add(id)
        if (windowFor(id) == null) {
            selected = id
            dockOpen = false
            settingsOpen = false
        }
    }

    internal fun openTerminalApp(tab: TerminalTab): Int? = showTerminalApp(tab, focus = true)

    internal fun closeTerminalApp(app: TerminalAppTab) {
        if (!terminalAppTabs.remove(app)) return
        if ((selected == app.id || app.id in windowTasks) && app.session in tabs) selectTab(app.session.id)
        restoreSelection()
    }

    private fun terminalAppChanged(tab: TerminalTab, open: Boolean) {
        if (open) {
            showTerminalApp(tab, focus = selected == tab.id)
        } else {
            terminalAppTabs.firstOrNull { it.session == tab }?.let(::closeTerminalApp)
        }
    }

    private fun showTerminalApp(tab: TerminalTab, focus: Boolean): Int? {
        if (tab !in tabs || tab.exited || !tab.running && !tab.alternate) return null
        val app = terminalAppTabs.firstOrNull { it.session == tab } ?: run {
            val title = tab.blocks.lastOrNull()?.command?.lineSequence()?.firstOrNull()?.trim()?.take(80)
            TerminalAppTab(nextId++, title.orEmpty().ifBlank { "终端应用" }, tab).also(terminalAppTabs::add)
        }
        if (focus) selectTab(app.id)
        return app.id
    }

    private val TerminalTab.label get() = if (exited) "$title · 已结束" else title

    internal fun labelFor(id: Int): String? = tabs.firstOrNull { it.id == id }?.label
        ?: terminalAppTabs.firstOrNull { it.id == id }?.title
        ?: graphics.tabs.firstOrNull { it.id == id }?.tabLabel

    private val GraphicsTab.tabLabel get() = wineContainer?.takeIf { it > 0 }?.let { "容器 $it · $title" } ?: title

    private fun visible(tab: GraphicsTab) = (tab.wineContainer != null) == (backendChoice == LinuxBackendChoice.WINE)

    internal fun labels(): List<Pair<Int, String>> = (tabs.map { it.id to it.label } +
        terminalAppTabs.map { it.id to it.title } + graphics.tabs.filter(::visible).map { it.id to it.tabLabel }).sortedBy { it.first }

    internal fun keyForTab(id: Int): String = windowKeys.getOrPut(id) { UUID.randomUUID().toString() }

    internal fun liveTab(key: String): Int? = windowKeys.entries.firstOrNull { it.value == key }?.key
        ?.takeUnless { id -> tabs.any { it.id == id && it.exited } || graphics.tabs.any { it.id == id && it.error != null } }

    internal fun windowFor(id: Int): String? {
        val parent = terminalAppTabs.firstOrNull { it.id == id }?.session?.id
        val owner = when {
            id in windowTasks -> id
            parent != null && parent in windowTasks -> parent
            else -> return null
        }
        return windowKeys[owner]
    }

    internal fun shownInWindow(id: Int): Int =
        terminalAppTabs.firstOrNull { it.session.id == id && it.id !in windowTasks }?.id ?: id

    internal fun claimWindow(key: String, task: Int, newTab: Int? = null): Int? {
        val id = newTab ?: liveTab(key) ?: return null
        if (newTab != null) {
            windowKeys.entries.firstOrNull { it.value == key && it.key != id }?.key?.let { old ->
                windowKeys.remove(old)
                windowTasks.remove(old)
            }
            windowKeys[id] = key
        }
        windowTasks[id] = task
        restoreSelection()
        return id
    }

    internal fun ownsWindow(id: Int, task: Int) = windowTasks[id] == task

    internal fun attachedTab(key: String, task: Int): Int? =
        windowKeys.entries.firstOrNull { it.value == key && ownsWindow(it.key, task) }?.key

    internal fun returnWindow(id: Int, task: Int) {
        if (!ownsWindow(id, task)) return
        val shown = shownInWindow(id)
        windowTasks.remove(id)
        selectTab(shown)
    }

    override fun onTaskRemoved(rootIntent: Intent) {
        super.onTaskRemoved(rootIntent)
        if (rootIntent.component?.className != TabWindowActivity::class.java.name) return
        val key = WindowLinks.windowKey(rootIntent) ?: return
        val id = windowKeys.entries.firstOrNull { it.value == key }?.key ?: return
        val task = windowTasks[id] ?: return
        if (getSystemService(ActivityManager::class.java).appTasks.none {
            runCatching { it.taskInfo.taskId == task }.getOrDefault(false)
        }) {
            returnWindow(id, task)
        }
    }

    private fun restoreSelection() {
        val openIds = labels().map { it.first }.toSet()
        windowKeys.keys.retainAll(openIds)
        windowTasks.keys.retainAll(openIds)
        recentTabs.retainAll(openIds + graphics.tabs.map { it.id })
        if (selected !in openIds || windowFor(selected) != null) {
            selected = recentTabs.lastOrNull { it in openIds && windowFor(it) == null }
                ?: openIds.lastOrNull { windowFor(it) == null } ?: 0
        }
        if (selected == 0) dockOpen = true
    }

    private fun graphicsChanged() {
        wineSessions.releaseIdle()
        restoreSelection()
        sessionEnded()
    }

    private fun recordActive() {
        preferences.edit().putBoolean("had_sessions", tabs.any { !it.exited } || graphics.activeCount > 0 || wineSessions.running).apply()
    }

    private fun sessionEnded() {
        backendSwitchError = null
        shutdownConsole?.takeIf { it.exited }?.let { console ->
            shutdownWatcher?.cancel()
            shutdownWatcher = null
            shutdownConsole = null
            shutdownState = UmlShutdown.IDLE
            val message = if (console.error == null) "UML 已关机" else "UML 异常退出，请检查控制台"
            Toast.makeText(this, message, Toast.LENGTH_LONG).show()
        }
        retiring.removeAll { it.exited }
        if (tabs.removeAll { it.rawConsole && it.exited && it.error == null }) restoreSelection()
        finishSwitchIfIdle()
        recordActive()
        if (tabs.any { !it.exited } || graphics.activeCount > 0 || wineSessions.running || graphics.installStatus != null) updateNotification()
        finishIfIdle()
    }

    private fun finishIfIdle() {
        if (installation !is Installation.Working && !installingSudo && graphics.installStatus == null &&
            graphics.activeCount == 0 && !wineSessions.running &&
            tabs.none { !it.exited } && retiring.none { !it.exited } && !umlRunning
        ) {
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
        }
    }

    private fun notification(): Notification {
        val reopen = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        val active = tabs.count { !it.exited } + graphics.activeCount
        val shutdown = PendingIntent.getService(
            this, 2, Intent(this, TerminalService::class.java).setAction(SHUTDOWN_UML),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        return Notification.Builder(this, CHANNEL)
            .setSmallIcon(android.R.drawable.ic_menu_manage)
            .setContentTitle(getString(R.string.app_name))
            .setContentText(when {
                umlRunning && shutdownState.pending -> shutdownState.message
                umlRunning -> "UML Linux 客体运行中 · $active 个会话"
                wineSessions.running -> "Wine 正在运行 · $active 个会话"
                active == 0 -> "正在准备运行环境"
                else -> "$active 个本地会话"
            })
            .setContentIntent(reopen)
            .apply { if (umlRunning && !shutdownState.pending) addAction(android.R.drawable.ic_lock_power_off, "正常关机", shutdown) }
            .setOngoing(true)
            .build()
    }

    private fun updateNotification() = getSystemService(NotificationManager::class.java).notify(1, notification())

    override fun onDestroy() {
        tabs.forEach(TerminalTab::terminate)
        retiring.forEach(TerminalTab::terminate)
        wineSessions.dispose()
        graphics.dispose()
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        internal const val WINE_DELETE = "wine_delete"
        internal const val WINE_SNAPSHOT = "wine_snapshot"
        internal const val WINE_RUNNER = "wine_runner"
        internal const val IMPORT_OFFICE = "import_office"
        internal const val DEPLOY_OFFICE = "deploy_office"
        internal const val OFFICE_SOURCE = "office_source"
        internal const val OFFICE_VERSION = "office_version"
        internal const val OFFICE_LANGUAGE = "office_language"
        internal const val WINE_OFFICE = "wine_office"
        internal const val CREATE_OFFICE = "create_office"
        internal const val WINE_APP = "wine_app"
        internal const val WINE_ADDON = "wine_addon"
        internal const val REMOVE_ADDON = "remove_addon"
        internal const val WINE_DRIVER = "wine_driver"
        internal const val DRIVER_HASH = "driver_hash"
        internal const val WINE_GPU = "wine_gpu"
        internal const val WINE_ID = "wine_id"
        internal const val INSTALL = "install"
        internal const val SHUTDOWN_UML = "shutdown_uml"
        internal const val UML_DESKTOP_KEY = "uml_desktop_key"
        internal const val UML_APP = "uml_app"
        internal const val START_DOCKER = "start_docker"
        internal const val INSTALL_SUDO = "install_sudo"
        internal const val ADD_TAB = "add_tab"
        internal const val KEEP_ALIVE = "keep_alive"
        internal const val ADD_TERMINAL_APP = "add_terminal_app"
        internal const val INSTALL_GRAPHICS = "install_graphics"
        internal const val ADD_GRAPHICS = "add_graphics"
        internal const val ADD_COMPATIBLE_CHROMIUM = "add_compatible_chromium"
        internal const val CHROMIUM_RENDERING = "chromium_rendering"
        internal const val APP_ID = "app_id"
        internal const val APP_NAME = "app_name"
        internal const val APP_COMMAND = "app_command"
        internal const val APP_FILE = "app_file"
        internal const val MAX_TABS = 8
        private const val CHANNEL = "linux_terminal"
    }
}

internal class TerminalTab(
    val id: Int,
    private val runtime: LinuxRuntime,
    private val scope: CoroutineScope,
    val app: TerminalApp? = null,
    private val onTerminalAppChanged: (TerminalTab, Boolean) -> Unit = { _, _ -> },
    private val startDirectory: String = DEBIAN_HOME,
    private val extraShell: Boolean = false,
    private val onExit: () -> Unit,
) {
    val rawConsole get() = runtime is UmlEnvironment
    val mainConsole get() = rawConsole && !extraShell
    val title = if (mainConsole) "UML Debian" else "${app?.name ?: "Bash"} $id"
    private var shellJob: kotlinx.coroutines.Job? = null
    @Volatile private var socket: android.net.LocalSocket? = null
    var showingStartupApp by mutableStateOf(app != null)
        private set
    private val requests = TerminalWriter()
    private var pasteBuffer: ByteArrayOutputStream? = null
    var inputWarning by mutableStateOf<String?>(null)
        private set
    @Volatile private var process: Process? = null
    private var handshake = false
    private var nextBlock = 1
    private var pendingCommand: String? = null
    private var closing = false
    val isClosing get() = closing
    private var control = false
    val blocks = mutableStateListOf<CommandBlock>()
    var draft by mutableStateOf("")
    var replyDraft by mutableStateOf("")
    var followTail = true
    var scrollIndex = 0
    var scrollOffset = 0
    var directoryFallback by mutableStateOf(false)
        private set
    var statusLine by mutableStateOf<String?>(null)
        private set
    val running get() = if (rawConsole) !closing && !exited && (socket != null || process?.isAlive == true)
        else !ready && !closing && !exited && blocks.lastOrNull()?.let { it.code == null } == true
    var directory by mutableStateOf(DEBIAN_HOME)
        private set
    var ready by mutableStateOf(false)
        private set
    var alternate by mutableStateOf(false)
        private set
    var rawMode by mutableStateOf(false)
    var exited by mutableStateOf(false)
        private set
    var error by mutableStateOf<String?>(null)
        private set
    val grids = mutableSetOf<TerminalGrid>()
    private fun redraw() = grids.forEach { it.postInvalidateOnAnimation() }
    private val output = object : TerminalOutput() {
        override fun write(data: ByteArray, offset: Int, count: Int) {
            pasteBuffer?.write(data, offset, count) ?: input(data.copyOfRange(offset, offset + count))
        }
        override fun titleChanged(oldTitle: String?, newTitle: String?) = Unit
        override fun onCopyTextToClipboard(text: String?) {
            val grid = grids.firstOrNull { it.hasWindowFocus() && it.hasFocus() } ?: return
            if (text != null && grid.clipboardSync) LinuxClipboard.copy(grid, text)
        }
        override fun onPasteTextFromClipboard() = Unit
        override fun onBell() = Unit
        override fun onColorsChanged() = Unit
    }
    val emulator = TerminalEmulator(output, 80, 24, 8, 16, 2000, TerminalClient)

    fun start() {
        val job = scope.launch {
            var writer: kotlinx.coroutines.Job? = null
            var timeout: kotlinx.coroutines.Job? = null
            try {
                if (extraShell && runtime is UmlEnvironment) {
                    runtime.openShell { peer ->
                        socket = peer
                        try {
                            writer = launch(Dispatchers.IO) {
                                try {
                                    DataOutputStream(peer.outputStream.buffered(16384)).use { requests.writeTo(it, true) }
                                } catch (_: IOException) {
                                    runCatching { peer.shutdownInput() }
                                }
                            }
                            streamOutput(peer.inputStream) { peer.shutdownInput() }
                        } finally {
                            socket = null
                        }
                    }
                    return@launch
                }
                val running = withContext(Dispatchers.IO) {
                    runtime.prepareRunner()
                    runtime.spawn(startDirectory).also { process = it }
                }
                if (!rawConsole) {
                    timeout = launch {
                        delay(15_000)
                        if (!handshake && !closing) {
                            error = "Bash 启动超时"
                            running.destroyForcibly()
                        }
                    }
                }
                writer = launch(Dispatchers.IO) {
                    try {
                        DataOutputStream(running.outputStream.buffered(16384)).use { sink ->
                            requests.writeTo(sink, rawConsole)
                        }
                    } catch (_: IOException) {
                        running.destroy()
                    }
                }
                withContext(Dispatchers.IO) {
                    streamOutput(running.inputStream) { running.destroy() }
                    val code = if (running.waitFor(1, TimeUnit.SECONDS)) running.exitValue() else 1
                    if (code != 0 && !closing) throw IOException("Linux 终端退出（$code）")
                }
            } catch (error: CancellationException) {
                throw error
            } catch (failure: Exception) {
                if (!closing && error == null) error = failure.localizedMessage ?: "会话已结束"
            } finally {
                blocks.lastOrNull()?.takeIf { it.code == null }?.seal()
                writer?.cancel()
                timeout?.cancel()
                terminate()
                if (!extraShell && runtime is UmlEnvironment) runtime.guestExited(process)
                exited = true
                ready = false
                replyDraft = ""
                statusLine = null
                alternate = false
                showingStartupApp = false
                onTerminalAppChanged(this@TerminalTab, false)
                onExit()
            }
        }
        if (extraShell) shellJob = job
    }

    private suspend fun streamOutput(input: java.io.InputStream, stop: () -> Unit) = coroutineScope {
        val batches = Channel<List<BackendEvent>>(4)
        val reader = launch(Dispatchers.IO) {
            try {
                if (rawConsole) {
                    withContext(Dispatchers.Main.immediate) { ready = true }
                    input.use { source ->
                        val buffer = ByteArray(32768)
                        while (true) {
                            val count = source.read(buffer)
                            if (count < 0) break
                            if (count > 0) batches.send(listOf(BackendEvent.Terminal(buffer.copyOf(count))))
                        }
                    }
                } else {
                    DataInputStream(input).use { source ->
                        val hello = source.readFrame()
                        if (hello?.kind != JSON_FRAME || hello.json().optString("type") != "hello" ||
                            hello.json().optInt("version") != PROTOCOL_VERSION
                        ) throw IOException("无法与 Warp 后端建立会话")
                        withContext(Dispatchers.Main.immediate) {
                            directoryFallback = hello.json().optBoolean("directory_fallback")
                        }
                        source.readBatches { batches.send(it) }
                    }
                }
            } finally {
                batches.close()
            }
        }
        try {
            withContext(Dispatchers.Main.immediate) {
                var busyNs = 0L
                var finished = 0L
                for (frames in batches) {
                    val started = System.nanoTime()
                    if (started - finished >= 1_000_000) busyNs = 0L
                    var dirty = false
                    for (frame in frames) {
                        receive(frame)
                        if (frame is BackendEvent.Terminal) dirty = true
                    }
                    if (!rawConsole) blocks.lastOrNull()?.publish()
                    if (dirty) redraw()
                    finished = System.nanoTime()
                    busyNs += finished - started
                    if (busyNs >= 7_000_000) {
                        delay(1)
                        busyNs = 0L
                    }
                }
            }
        } catch (failure: Throwable) {
            if (reader.isActive) {
                runCatching { stop() }
                runCatching { input.close() }
            }
            throw failure
        } finally {
            batches.cancel()
            reader.cancel()
        }
    }

    private fun receive(event: BackendEvent) {
        when (event) {
            is BackendEvent.Terminal -> emulator.append(event.data, event.data.size)
            is BackendEvent.Started -> {
                blocks.lastOrNull()?.publish()
                ready = false
                replyDraft = ""
                statusLine = null
                if (blocks.size >= 100) blocks.removeAt(0)
                val commandId = event.id
                blocks.add(CommandBlock(nextBlock++, pendingCommand ?: event.command, batched = true) {
                    if (commandId > 0) {
                        val message = JSONObject().put("type", "mute_block").put("id", commandId)
                        requests.offer(Frame(JSON_FRAME, message.toString().toByteArray()))
                    }
                })
                pendingCommand = null
            }
            is Output -> blocks.lastOrNull()?.takeIf { it.code == null }?.append(event)
            is BackendEvent.LineEdit -> blocks.lastOrNull()?.takeIf { it.code == null }?.editLine(event.operation, event.column)
            is BackendEvent.Status -> statusLine = event.text
            is BackendEvent.Finished -> {
                blocks.lastOrNull()?.takeIf { it.code == null }?.code = event.code
                replyDraft = ""
                statusLine = null
                onTerminalAppChanged(this, false)
            }
            is BackendEvent.Prompt -> {
                val firstPrompt = !handshake
                handshake = true
                pendingCommand = null
                ready = true
                event.directory?.let { directory = it }
                if (firstPrompt && app != null) {
                    draft = app.startupCommand
                    submit(app.command)
                } else {
                    showingStartupApp = false
                    onTerminalAppChanged(this, false)
                }
            }
            is BackendEvent.Screen -> {
                val wasAlternate = alternate
                alternate = event.alternate
                if (!wasAlternate && alternate && !showingStartupApp) onTerminalAppChanged(this, true)
            }
            BackendEvent.Unknown -> Unit
            is BackendEvent.Exit -> blocks.lastOrNull()?.takeIf { it.code == null }?.code = event.code
        }
    }

    fun submit() = submit(draft)

    private fun submit(label: String) {
        if (!ready || draft.isBlank() || pendingCommand != null) return
        if (!enqueuePaste(draft, submit = true)) return
        pendingCommand = label
        draft = ""
        ready = false
    }

    fun sendReply() {
        if (!running) return
        val line = replyDraft.replace('\r', ' ').replace('\n', ' ')
        if (send(Frame(TERMINAL_FRAME, (line + '\r').toByteArray()))) replyDraft = ""
    }

    fun input(bytes: ByteArray) {
        if (!closing && !exited && bytes.isNotEmpty()) send(Frame(TERMINAL_FRAME, bytes))
    }

    private fun enqueuePaste(text: String, submit: Boolean): Boolean {
        if (closing || exited) return false
        if (text.length > TerminalWriter.MAX_INPUT) {
            inputWarning = "粘贴内容超过 4 MiB，请分段发送"
            return false
        }
        val buffer = ByteArrayOutputStream(text.length)
        pasteBuffer = buffer
        try {
            emulator.paste(text)
        } finally {
            pasteBuffer = null
        }
        if (submit) buffer.write(13)
        return send(Frame(TERMINAL_FRAME, buffer.toByteArray()))
    }

    fun text(value: String) {
        if (control && value.length == 1 && value[0].uppercaseChar() in '@'..'_') {
            input(byteArrayOf((value[0].uppercaseChar().code - 64).toByte()))
        } else input(value.toByteArray())
        control = false
    }

    fun paste(text: String) { enqueuePaste(text, submit = false) }

    fun control() { control = !control }

    fun key(code: Int, modifiers: Int = 0): Boolean {
        val sequence = KeyHandler.getCode(code, modifiers, emulator.isCursorKeysApplicationMode,
            emulator.isKeypadApplicationMode) ?: return false
        input(sequence.toByteArray())
        control = false
        return true
    }

    fun resize(columns: Int, rows: Int, cellWidth: Int, cellHeight: Int) {
        if (exited || closing) return
        if (emulator.mColumns != columns || emulator.mRows != rows) {
            emulator.resize(columns, rows, cellWidth, cellHeight)
            redraw()
            send(json("resize") { put("columns", columns); put("rows", rows) })
        }
    }

    fun close() {
        if (closing || exited) return
        closing = true
        if (extraShell) {
            terminate()
            return
        }
        send(json("close"))
        requests.close()
        scope.launch {
            delay(2_000)
            if (!exited) process?.destroyForcibly()
        }
    }

    fun terminate() {
        requests.cancel()
        runCatching { socket?.shutdownInput() }
        runCatching { socket?.shutdownOutput() }
        if (!exited && closing) shellJob?.cancel()
        process?.destroy()
    }

    private fun send(frame: Frame): Boolean {
        val accepted = requests.offer(frame)
        if (frame.kind == TERMINAL_FRAME && !closing && !exited) {
            inputWarning = when {
                accepted -> null
                frame.data.size > TerminalWriter.MAX_INPUT -> "输入超过 4 MiB，请分段发送"
                else -> "输入队列已满，本次输入未发送，请稍后重试"
            }
        }
        return accepted
    }

    private fun json(type: String, contents: JSONObject.() -> Unit = {}) =
        Frame(JSON_FRAME, JSONObject().put("type", type).apply(contents).toString().toByteArray())
}

private object TerminalClient : TerminalSessionClient {
    override fun onTextChanged(session: TerminalSession) = Unit
    override fun onTitleChanged(session: TerminalSession) = Unit
    override fun onSessionFinished(session: TerminalSession) = Unit
    override fun onCopyTextToClipboard(session: TerminalSession, text: String?) = Unit
    override fun onPasteTextFromClipboard(session: TerminalSession?) = Unit
    override fun onBell(session: TerminalSession) = Unit
    override fun onColorsChanged(session: TerminalSession) = Unit
    override fun onTerminalCursorStateChange(state: Boolean) = Unit
    override fun setTerminalShellPid(session: TerminalSession, pid: Int) = Unit
    override fun getTerminalCursorStyle(): Int? = null
    override fun logError(tag: String?, message: String?) = Unit
    override fun logWarn(tag: String?, message: String?) = Unit
    override fun logInfo(tag: String?, message: String?) = Unit
    override fun logDebug(tag: String?, message: String?) = Unit
    override fun logVerbose(tag: String?, message: String?) = Unit
    override fun logStackTraceWithMessage(tag: String?, message: String?, error: Exception?) = Unit
    override fun logStackTrace(tag: String?, error: Exception?) = Unit
}
