package dev.warpterminal.mobile

import android.content.ComponentName
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.Bundle
import android.os.IBinder
import android.view.KeyEvent
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.nestedscroll.NestedScrollConnection
import androidx.compose.ui.input.nestedscroll.NestedScrollSource
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.layout.layout
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.content.ContextCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

abstract class SessionActivity : ComponentActivity() {
    @Composable
    internal abstract fun SessionContent(
        service: TerminalService, bars: WindowInsetsControllerCompat, appearance: Appearance,
        changeAppearance: (Appearance) -> Unit,
    )

    private var terminal by mutableStateOf<TerminalService?>(null)
    protected val boundService get() = terminal
    // Multiple freeform activities can be RESUMED. Only the active one owns the flag.
    private var topResumed = false
    private var keepScreenRequested = false

    private fun updateScreenOn() {
        val flag = WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
        if (topResumed && keepScreenRequested) window.addFlags(flag) else window.clearFlags(flag)
    }

    private val playbackOwner = Any()
    private var resumed = false

    override fun onResume() {
        super.onResume()
        resumed = true
        terminal?.umlPlayer?.foreground(playbackOwner)
    }

    override fun onPause() {
        resumed = false
        terminal?.umlPlayer?.background(playbackOwner)
        super.onPause()
    }

    override fun onTopResumedActivityChanged(isTopResumedActivity: Boolean) {
        super.onTopResumedActivityChanged(isTopResumedActivity)
        topResumed = isTopResumedActivity
        if (topResumed) terminal?.umlPlayer?.foreground(playbackOwner)
        updateScreenOn()
    }

    private val connection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName, service: IBinder) {
            terminal = (service as TerminalService.LocalBinder).service
            if (resumed) terminal?.umlPlayer?.foreground(playbackOwner)
        }
        override fun onServiceDisconnected(name: ComponentName) { terminal = null }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.light(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.light(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT),
        )
        bindService(Intent(this, TerminalService::class.java), connection, Context.BIND_AUTO_CREATE)
        setContent {
            val prefs = remember { getSharedPreferences("appearance", MODE_PRIVATE) }
            fun readAppearance() = Appearance.restore(prefs.getString("palette", null), prefs.getString("size", null),
                prefs.getBoolean("compactDock", false), prefs.getBoolean("shortcutKeys", true),
                prefs.getBoolean("automaticIme", false), prefs.getBoolean("clipboardSync", true),
                prefs.getBoolean("touchpad", false))
            var appearance by remember { mutableStateOf(readAppearance()) }
            DisposableEffect(prefs) {
                val listener = android.content.SharedPreferences.OnSharedPreferenceChangeListener { _, _ ->
                    appearance = readAppearance()
                }
                prefs.registerOnSharedPreferenceChangeListener(listener)
                onDispose { prefs.unregisterOnSharedPreferenceChangeListener(listener) }
            }
            val bars = remember { WindowCompat.getInsetsController(window, window.decorView) }
            LaunchedEffect(appearance.palette) {
                bars.isAppearanceLightStatusBars = appearance.palette == Palette.Sky
                bars.isAppearanceLightNavigationBars = appearance.palette == Palette.Sky
            }
            MaterialTheme(colorScheme = appearance.palette.colors) {
                Box(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background)) {
                    CompositionLocalProvider(LocalAppearance provides appearance,
                        LocalContentColor provides MaterialTheme.colorScheme.onSurface) {
                        val service = terminal
                        if (service?.backendChoice == LinuxBackendChoice.UML &&
                            service.uml.running() && service.uml.keepScreenOn) {
                            DisposableEffect(window) {
                                keepScreenRequested = true
                                updateScreenOn()
                                onDispose {
                                    keepScreenRequested = false
                                    updateScreenOn()
                                }
                            }
                        }
                        if (service == null) {
                            Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                                CircularProgressIndicator()
                            }
                        } else {
                            UmlVideoDialog(service.umlPlayer, playbackOwner)
                            SessionContent(service, bars, appearance, changeAppearance = { next ->
                                appearance = next
                                prefs.edit().putString("palette", next.palette.name).putString("size", next.size.name)
                                    .putBoolean("compactDock", next.compactDock).putBoolean("shortcutKeys", next.shortcutKeys)
                                    .putBoolean("automaticIme", next.automaticIme).putBoolean("clipboardSync", next.clipboardSync)
                                    .putBoolean("touchpad", next.touchpad).remove("transparency").apply()
                            })
                        }
                    }
                }
            }
        }
    }

    internal fun startTerminal(intent: Intent) {
        ContextCompat.startForegroundService(this, intent.setClass(this, TerminalService::class.java))
    }

    override fun onDestroy() {
        terminal?.umlPlayer?.destroy(playbackOwner)
        unbindService(connection)
        super.onDestroy()
    }
}

class MainActivity : SessionActivity() {
    @Composable
    internal override fun SessionContent(
        service: TerminalService, bars: WindowInsetsControllerCompat, appearance: Appearance,
        changeAppearance: (Appearance) -> Unit,
    ) = TerminalHome(service, bars, appearance, changeAppearance, ::startTerminal)
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun TerminalHome(service: TerminalService, bars: WindowInsetsControllerCompat, appearance: Appearance,
    changeAppearance: (Appearance) -> Unit, start: (Intent) -> Unit) {
    val notices = remember { SnackbarHostState() }
    val activity = LocalContext.current as Activity
    val graphics = service.graphics
    val tawcBackend = service.backendChoice == LinuxBackendChoice.TAWCROOT
    val wineBackend = service.backendChoice == LinuxBackendChoice.WINE
    val ready = service.installation == Installation.Ready
    val notifications = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { }
    var requestedNotifications by rememberSaveable { mutableStateOf(false) }
    LaunchedEffect(service.backendChoice) {
        if (android.os.Build.VERSION.SDK_INT >= 33 && !requestedNotifications &&
            (wineBackend || service.backendChoice == LinuxBackendChoice.UML) &&
            activity.checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS) !=
                android.content.pm.PackageManager.PERMISSION_GRANTED) {
            requestedNotifications = true
            notifications.launch(android.Manifest.permission.POST_NOTIFICATIONS)
        }
    }
    LaunchedEffect(service.umlNotice) {
        service.umlNotice?.let { notices.showSnackbar(it); service.clearUmlNotice() }
    }
    val selected = service.selected.takeIf { it != 0 && ready }
    val dock = ready && (service.dockOpen || selected == null)
    val settings = service.settingsOpen
    var openWineAddons by rememberSaveable { mutableStateOf(false) }
    val gui = !dock && graphics.tabs.any { it.id == selected }
    var owner by rememberSaveable { mutableStateOf<Int?>(null) }
    val activeOwner = fullscreenOwner(owner, selected.takeUnless { dock || settings || gui })
    val fullscreen = activeOwner != null
    if (owner != activeOwner) SideEffect { owner = activeOwner }
    DisposableEffect(fullscreen, bars) {
        if (fullscreen) {
            val previous = bars.systemBarsBehavior
            bars.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            bars.hide(WindowInsetsCompat.Type.systemBars())
            onDispose {
                bars.show(WindowInsetsCompat.Type.systemBars())
                bars.systemBarsBehavior = previous
            }
        } else onDispose { }
    }
    val ime = WindowInsets.ime
    val density = LocalDensity.current
    val imeOpen by remember(ime, density) { derivedStateOf { ime.getBottom(density) > 0 } }
    BackHandler(enabled = fullscreen && !imeOpen) { owner = null }
    BackHandler(enabled = !settings && dock && selected != null && !imeOpen) { selected?.let(service::selectTab) }
    BackHandler(enabled = !settings && gui && !imeOpen) { service.openDock() }
    var shortcutTab by rememberSaveable { mutableStateOf<Int?>(null) }
    var showCommand by rememberSaveable { mutableStateOf(false) }
    var confirmApp by remember { mutableStateOf<LinuxApp?>(null) }
    val keyboard = LocalSoftwareKeyboardController.current
    LaunchedEffect(service.selected, dock, settings) { keyboard?.hide() }
    var apps by remember(service.backendChoice) { mutableStateOf<List<LinuxApp>?>(null) }
    var scanError by remember { mutableStateOf(false) }
    var refresh by remember { mutableIntStateOf(0) }
    val scanning = ready && !wineBackend && (dock || (tawcBackend && settings))
    LaunchedEffect(scanning, ready, service.backendChoice, service.umlRunning, graphics.installRevision, refresh) {
        if (!scanning) return@LaunchedEffect
        if (!tawcBackend) {
            val desktop = service.uml.desktop
            suspend fun loadApps() {
                try {
                    apps = desktop.snapshot()
                    scanError = false
                } catch (error: CancellationException) {
                    throw error
                } catch (_: Exception) {
                    scanError = true
                }
            }
            if (service.uml.running()) desktop.updates().collect { loadApps() } else loadApps()
            return@LaunchedEffect
        }
        graphics.detectGraphics(includeChromium = true)
        scanError = false
        try {
            apps = graphics.apps()
        } catch (error: CancellationException) {
            throw error
        } catch (_: Exception) {
            scanError = true
        } catch (_: LinkageError) {
            scanError = true
        }
        if (scanError) apps = emptyList()
    }
    fun activateTab(id: Int) {
        val windowKey = service.windowFor(id)
        if (windowKey == null) service.selectTab(id) else WindowLinks.open(activity, windowKey)
    }
    fun openApp(app: TerminalApp) {
        start(Intent(TerminalService.ADD_TERMINAL_APP)
            .putExtra(TerminalService.APP_NAME, app.name)
            .putExtra(TerminalService.APP_COMMAND, app.command))
    }
    fun openGraphics(app: LinuxApp, rendering: ChromiumRendering) {
        start(Intent(TerminalService.KEEP_ALIVE))
        service.launchGraphics(app, app.isDebianChromium, rendering)
    }
    fun detach(id: Int) {
        keyboard?.hide()
        WindowLinks.open(activity, service.keyForTab(id), adjacent = true)
    }
    val showHeader = !fullscreen && !settings && !gui
    TabViewport(appearance.size, fullscreen, exit = { owner = null }) {
        // Keep the same composition slot when the app bar disappears so that
        // file transfers and activity results survive switching to another tab.
        TopAppBar(
            modifier = if (showHeader) Modifier else Modifier.height(0.dp),
            windowInsets = WindowInsets(0),
            title = {},
            actions = {
                if (ready) key(service.backendChoice) { FileActions(service.runtime, notices, visible = showHeader) }
                if (showHeader) {
                    if (!dock && selected != null) ToolbarMenuButton(button = { open ->
                        IconButton(onClick = open) { Glyph(Symbol.More, "更多") }
                    }) { dismiss ->
                        DropdownMenuItem(text = { Text("当前标签全屏") }, onClick = { dismiss(); owner = selected })
                        DropdownMenuItem(text = { Text("在独立窗口打开") },
                            enabled = service.tabs.none { it.id == selected && it.exited },
                            onClick = { dismiss(); detach(selected) })
                        if (tawcBackend) DropdownMenuItem(text = { Text("创建桌面快捷方式") }, onClick = { dismiss(); shortcutTab = selected })
                    }
                    IconButton(onClick = { openWineAddons = false; service.settingsOpen = true }) { Glyph(Symbol.Settings, "设置") }
                }
            },
        )
        if (settings) {
            SettingsPage(service, if (ready) apps else emptyList(), scanError, { refresh++ }, appearance, changeAppearance,
                openWineAddons = openWineAddons, start = start,
                installGraphics = { start(Intent(TerminalService.INSTALL_GRAPHICS)) },
                installSudo = { start(Intent(TerminalService.INSTALL_SUDO)) },
                shutdownUml = { start(Intent(TerminalService.SHUTDOWN_UML)) })
        } else when (val state = service.installation) {
            Installation.Absent -> if (service.backendChoice == null) {
                EnvironmentPicker(service.uml) { choice, resources ->
                    service.chooseBackend(choice, resources)
                    if (choice != LinuxBackendChoice.WINE) start(Intent(TerminalService.INSTALL))
                }
            } else if (wineBackend) WineInstall(null, start) else InstallCard(
                if (service.backendChoice == LinuxBackendChoice.UML) "离线安装 UML Debian" else "在手机上安装 Debian",
                if (service.backendChoice == LinuxBackendChoice.UML) {
                    "从安装包创建独立磁盘，无需联网。"
                } else "首次安装需要联网和 600 MB 可用空间。",
                if (service.backendChoice == LinuxBackendChoice.UML) "安装 UML" else "安装 Debian",
            ) { start(Intent(TerminalService.INSTALL)) }
            is Installation.Working -> Column(Modifier.padding(24.dp), verticalArrangement = Arrangement.spacedBy(16.dp)) {
                Text(state.message, style = MaterialTheme.typography.titleMedium)
                if (state.percent != null) LinearProgressIndicator(progress = { state.percent }, Modifier.fillMaxWidth())
                else LinearProgressIndicator(Modifier.fillMaxWidth())
            }
            is Installation.Failed -> if (wineBackend) WineInstall(state.message, start) else InstallCard("安装未完成", state.message, "重试") {
                start(Intent(TerminalService.INSTALL))
            }
            Installation.Ready -> {
                if (dock) {
                    if (service.interrupted) Text("上次会话已结束", Modifier.padding(horizontal = 16.dp))
                    service.sudoInstallError?.let { Text(it, Modifier.padding(horizontal = 16.dp), color = MaterialTheme.colorScheme.error) }
                    if (wineBackend) WineDock(service, start, Modifier.weight(1f), ::activateTab) {
                        openWineAddons = true
                        service.settingsOpen = true
                    } else Dock(apps, scanError, { refresh++ }, graphics, if (tawcBackend) null else service.uml,
                        service.tabs.size < TerminalService.MAX_TABS,
                        builtin = { item ->
                            when (item) {
                                Builtin.Bash -> start(Intent(TerminalService.ADD_TAB))
                                Builtin.OpenCode -> openApp(TerminalApp.OpenCode)
                                Builtin.Vim -> openApp(TerminalApp.Vim)
                                Builtin.Command -> showCommand = true
                                Builtin.Docker -> start(Intent(TerminalService.START_DOCKER))
                                Builtin.Mousepad, Builtin.Chromium, Builtin.ChromiumGpu, Builtin.Virgl ->
                                    start(Intent(TerminalService.UML_APP).putExtra(TerminalService.APP_ID, item.name.uppercase()))
                            }
                        }, builtins = if (tawcBackend) listOf(Builtin.Bash, Builtin.OpenCode, Builtin.Vim, Builtin.Command)
                            else listOf(Builtin.Bash, Builtin.Docker, Builtin.Mousepad, Builtin.Chromium,
                                Builtin.ChromiumGpu, Builtin.Virgl),
                        open = open@{ app ->
                            keyboard?.hide()
                            if (!tawcBackend) {
                                start(Intent(TerminalService.UML_APP)
                                    .putExtra(TerminalService.APP_ID, UmlAction.DESKTOP.name)
                                    .putExtra(TerminalService.UML_DESKTOP_KEY, app.id))
                                return@open
                            }
                            val existing = graphics.existingElectron(app)
                            when {
                                existing != null -> activateTab(existing)
                                app.confirmLaunch -> confirmApp = app
                                else -> openGraphics(app, graphics.launchPreferences.tawcMode(app))
                            }
                        }, modifier = Modifier.weight(1f).fillMaxWidth())
                } else if (selected != null) {
                    HostedTab(service, selected, Modifier.weight(1f), !fullscreen,
                        guiActions = GuiActions(service::openDock, { shortcutTab = selected }, { detach(selected) }),
                        activate = ::activateTab)
                }
                if (!fullscreen && !gui) SessionBar(service, selected.takeUnless { dock }, ::activateTab)
            }
        }
        SnackbarHost(notices)
    }
    if (tawcBackend) shortcutTab?.let { id -> TabShortcutDialog(service, id) { shortcutTab = null } }
    if (showCommand && ready) TerminalCommandPicker(close = { showCommand = false }, open = {
        showCommand = false
        openApp(it)
    })
    confirmApp?.let { app ->
        GraphicsLaunchConfirmation(app, graphics, cancel = { confirmApp = null }) { mode ->
            confirmApp = null
            openGraphics(app, mode)
        }
    }
}

@Composable
private fun SessionBar(service: TerminalService, selected: Int?, activate: (Int) -> Unit) {
    val labels = service.labels()
    if (labels.isEmpty()) return
    val state = rememberLazyListState()
    LaunchedEffect(selected, labels.size) {
        val index = labels.indexOfFirst { it.first == selected }
        if (index >= 0) state.scrollToItem(index)
    }
    Surface(Modifier.fillMaxWidth(), color = MaterialTheme.colorScheme.surfaceContainer) {
        Row(Modifier.padding(horizontal = 12.dp, vertical = 6.dp), verticalAlignment = Alignment.CenterVertically) {
            androidx.compose.foundation.lazy.LazyRow(Modifier.weight(1f), state = state,
                horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                items(labels, key = { it.first }) { (id, label) ->
                    val detached = service.windowFor(id) != null
                    FilterChip(selected = id == selected, onClick = { activate(id) },
                        label = { Text(if (detached) "$label · 独立窗口" else label, Modifier.widthIn(max = 210.dp),
                            maxLines = 1, overflow = TextOverflow.MiddleEllipsis) },
                        border = null, shape = MaterialTheme.shapes.large)
                }
            }
            FilledTonalIconButton(onClick = service::openDock) { Glyph(Symbol.Add, "打开程序坞") }
        }
    }
}

@Composable
internal fun HostedTab(service: TerminalService, id: Int, modifier: Modifier, showToolbar: Boolean,
    guiActions: GuiActions,
    windowMenu: (@Composable () -> Unit)? = null,
    activate: (Int) -> Unit) = key(id) {
    val terminal = service.tabs.firstOrNull { it.id == id }
    val application = service.terminalAppTabs.firstOrNull { it.id == id }
    val graphics = service.graphics.tabs.firstOrNull { it.id == id }
    when {
        terminal?.showingStartupApp == true -> TerminalAppPanel(terminal.title, terminal, modifier,
            showToolbar, windowMenu, closesSession = true) { service.closeTab(terminal) }
        terminal?.rawConsole == true -> TerminalAppPanel(if (terminal.mainConsole) "UML Debian 控制台" else terminal.title, terminal, modifier,
            showToolbar, windowMenu, closesSession = true) { service.closeTab(terminal) }
        terminal != null -> SessionPanel(terminal, modifier, showToolbar, windowMenu,
            appActive = terminal.alternate || service.terminalAppTabs.any { it.session == terminal },
            openApp = { service.openTerminalApp(terminal)?.let(activate) },
            close = { service.closeTab(terminal) })
        application != null -> TerminalAppPanel(application.title, application.session, modifier, showToolbar, windowMenu) {
            service.closeTerminalApp(application)
        }
        graphics != null -> GraphicsPanel(graphics, modifier, service, guiActions, activate)
        else -> Unit
    }
}

@Composable
internal fun TabViewport(size: TerminalSize, fullscreen: Boolean, exit: () -> Unit,
    content: @Composable ColumnScope.() -> Unit) {
    Box(Modifier.fillMaxSize().safeDrawingPadding().imePadding()) {
        ToolbarMenuHost {
            CompositionLocalProvider(LocalTerminalSize provides size) {
                Column(Modifier.fillMaxSize(), content = content)
            }
            if (fullscreen) FilledTonalButton(onClick = exit,
                modifier = Modifier.align(Alignment.TopEnd).padding(end = 4.dp),
                contentPadding = PaddingValues(horizontal = 8.dp)) { Text("退出全屏") }
        }
    }
}

@Composable
private fun TerminalCommandPicker(close: () -> Unit, open: (TerminalApp) -> Unit) {
    var command by rememberSaveable { mutableStateOf("") }
    AlertDialog(
        onDismissRequest = close,
        title = { Text("打开终端应用") },
        text = {
            OutlinedTextField(command, { if (it.length <= 4096) command = it },
                label = { Text("命令与参数") }, singleLine = true, modifier = Modifier.fillMaxWidth())
        },
        confirmButton = {
            TextButton(enabled = command.isNotBlank(), onClick = {
                val input = command.trim()
                open(TerminalApp(input.take(80), input))
            }) { Text("打开") }
        },
        dismissButton = { TextButton(onClick = close) { Text("取消") } },
    )
}

@Composable
private fun AppTabToolbar(title: String, keyboardReady: Boolean, keyboard: () -> Unit, close: () -> Unit,
    windowMenu: (@Composable () -> Unit)?, closeLabel: String = "关闭标签") {
    Row(Modifier.fillMaxWidth().background(MaterialTheme.colorScheme.surfaceContainerLow).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically) {
        Text(title, Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis)
        TextButton(onClick = keyboard, enabled = keyboardReady) { Text("键盘") }
        TextButton(onClick = close) { Text(closeLabel) }
        windowMenu?.invoke()
    }
}

@Composable
private fun TerminalAppPanel(
    title: String,
    tab: TerminalTab,
    modifier: Modifier,
    showToolbar: Boolean,
    windowMenu: (@Composable () -> Unit)?,
    closesSession: Boolean = false,
    close: () -> Unit,
) {
    var view by remember { mutableStateOf<TerminalGrid?>(null) }
    var confirmClose by rememberSaveable { mutableStateOf(false) }
    Column(modifier.fillMaxWidth()) {
        if (showToolbar) AppTabToolbar(title, view != null, keyboard = { view?.showKeyboard() }, close = {
            if (closesSession && tab.running && !tab.mainConsole) confirmClose = true else close()
        }, windowMenu = windowMenu, closeLabel = if (tab.mainConsole && !tab.exited) "隐藏控制台" else "关闭标签")
        tab.inputWarning?.let { Text(it, color = MaterialTheme.colorScheme.error) }
        if (tab.rawConsole) tab.error?.let { Text(it, color = MaterialTheme.colorScheme.error) }
        TerminalSurface(tab, Modifier.weight(1f)) { view = it }
    }
    if (confirmClose) {
        AlertDialog(
            onDismissRequest = { confirmClose = false },
            title = { Text(if (tab.rawConsole) "关闭此 Bash 会话？" else "关闭终端应用？") },
            text = {
                Text(if (tab.rawConsole) "此终端中的程序将结束，其他 Bash 和 UML 继续运行。"
                    else "如有未保存的更改，请先在应用内保存。关闭标签将结束此会话。")
            },
            confirmButton = {
                TextButton(onClick = close) { Text("关闭标签") }
            },
            dismissButton = { TextButton(onClick = { confirmClose = false }) { Text("取消") } },
        )
    }
}

@Composable
private fun TerminalSurface(tab: TerminalTab, modifier: Modifier, onView: (TerminalGrid?) -> Unit = {}) {
    val clipboard = LocalClipboardManager.current
    val fontPx = gridFontPixels()
    val light = LocalAppearance.current.palette == Palette.Sky
    val sync = LocalAppearance.current.clipboardSync
    Column(modifier.fillMaxWidth()) {
        AndroidView(
            factory = { context -> TerminalGrid(context, tab, fontPx).also(onView) },
            update = { it.lightSurface = light; it.clipboardSync = sync; it.setFontPixels(fontPx) },
            modifier = Modifier.fillMaxWidth().weight(1f),
            onRelease = { onView(null) },
        )
        if (LocalAppearance.current.shortcutKeys) Row(Modifier.fillMaxWidth()
            .background(MaterialTheme.colorScheme.surfaceContainerLow).horizontalScroll(rememberScrollState())) {
            TextButton(onClick = { tab.control() }) { Text("Ctrl") }
            TextButton(onClick = { tab.input(byteArrayOf(3)) }) { Text("Ctrl+C") }
            Shortcut("Esc", KeyEvent.KEYCODE_ESCAPE, tab)
            Shortcut("Tab", KeyEvent.KEYCODE_TAB, tab)
            Shortcut("←", KeyEvent.KEYCODE_DPAD_LEFT, tab)
            Shortcut("↑", KeyEvent.KEYCODE_DPAD_UP, tab)
            Shortcut("↓", KeyEvent.KEYCODE_DPAD_DOWN, tab)
            Shortcut("→", KeyEvent.KEYCODE_DPAD_RIGHT, tab)
            TextButton(onClick = { clipboard.getText()?.text?.let(tab::paste) }) { Text("粘贴") }
            TextButton(onClick = { tab.grids.firstOrNull { it.hasWindowFocus() }?.copyVisible() }) { Text("复制可见文本") }
        }
    }
}

@Composable
private fun EnvironmentPicker(uml: UmlEnvironment, choose: (LinuxBackendChoice, UmlResources) -> Unit) {
    var selected by rememberSaveable { mutableStateOf<LinuxBackendChoice?>(null) }
    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.TopCenter) {
        Column(Modifier.widthIn(max = 600.dp).fillMaxWidth().verticalScroll(rememberScrollState()).padding(20.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Text("选择运行环境", style = MaterialTheme.typography.headlineMedium)
            Text("三个环境分别保存数据，可在设置中切换。", color = MaterialTheme.colorScheme.onSurfaceVariant)
            for (backend in LinuxBackendChoice.entries) {
                val umlChoice = backend == LinuxBackendChoice.UML
                val enabled = !umlChoice || umlSupported()
                val chosen = selected == backend
                OutlinedCard(onClick = { selected = backend }, enabled = enabled, modifier = Modifier.fillMaxWidth(),
                    colors = CardDefaults.outlinedCardColors(containerColor = if (chosen)
                        MaterialTheme.colorScheme.secondaryContainer else MaterialTheme.colorScheme.surface),
                    border = androidx.compose.foundation.BorderStroke(if (chosen) 2.dp else 1.dp,
                        if (chosen) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.outlineVariant)) {
                    Row(Modifier.fillMaxWidth().padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
                        RadioButton(chosen, onClick = null, enabled = enabled)
                        Column(Modifier.padding(start = 16.dp)) {
                            Text(backend.label, style = MaterialTheme.typography.titleMedium)
                            Text(when {
                                !enabled -> "需要 ARM64 Android 11 及以上和 4 或 16 KiB 系统页"
                                backend == LinuxBackendChoice.WINE -> "Windows 应用 · 独立容器 · Wayland / XWayland"
                                umlChoice -> "离线安装 · 独立内核 · 支持 Docker"
                                else -> "联网安装 · 轻量终端 · 多标签"
                            }, style = MaterialTheme.typography.bodyMedium)
                        }
                    }
                }
            }
            if (selected == LinuxBackendChoice.UML) {
                UmlResourceFields(uml) { value ->
                    Button(enabled = value != null && umlSupported(), modifier = Modifier.fillMaxWidth(),
                        onClick = { value?.let { choose(LinuxBackendChoice.UML, it) } }) { Text("安装 UML Debian") }
                }
            } else {
                Button(enabled = selected != null, modifier = Modifier.fillMaxWidth(),
                    onClick = { selected?.let { choose(it, uml.resources) } }) {
                    Text(selected?.let { "安装 " + it.label } ?: "选择后继续")
                }
            }
        }
    }
}

@Composable
private fun InstallCard(title: String, body: String, action: String = "安装 Debian", onClick: () -> Unit) {
    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.TopCenter) {
      Column(Modifier.widthIn(max = 600.dp).fillMaxWidth().verticalScroll(rememberScrollState()).padding(24.dp),
          verticalArrangement = Arrangement.spacedBy(16.dp)) {
        Text(title, style = MaterialTheme.typography.headlineSmall)
        Text(body, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Button(onClick = onClick) { Text(action) }
      }
    }
}

@Composable
private fun SessionPanel(
    tab: TerminalTab,
    modifier: Modifier,
    showToolbar: Boolean,
    windowMenu: (@Composable () -> Unit)?,
    appActive: Boolean,
    openApp: () -> Unit,
    close: () -> Unit,
) {
    val raw = tab.rawMode && !appActive
    val state = rememberLazyListState(tab.scrollIndex, tab.scrollOffset)
    var followTail by remember { mutableStateOf(tab.followTail) }
    LaunchedEffect(state) {
        snapshotFlow { state.firstVisibleItemIndex to state.firstVisibleItemScrollOffset }.collect { (index, offset) ->
            tab.scrollIndex = index
            tab.scrollOffset = offset
        }
    }
    SideEffect { tab.followTail = followTail }
    val manualScroll = remember(state) {
        object : NestedScrollConnection {
            override fun onPreScroll(available: Offset, source: NestedScrollSource): Offset {
                if (source == NestedScrollSource.UserInput && available.y > 0 && state.canScrollBackward) {
                    followTail = false
                }
                return Offset.Zero
            }
        }
    }
    Column(modifier) {
        if (showToolbar) SessionToolbar(tab, raw, appActive, followTail, { followTail = true }, openApp, close, windowMenu)
        if (tab.directoryFallback) Text("快捷方式的工作目录不可用，已打开 $DEBIAN_HOME。",
            Modifier.padding(horizontal = 12.dp, vertical = 4.dp), style = MaterialTheme.typography.bodySmall)
        tab.inputWarning?.let { Text(it, color = MaterialTheme.colorScheme.error) }
        tab.error?.let { Text(it, Modifier.padding(16.dp), color = MaterialTheme.colorScheme.error) }
        if (raw) {
            TerminalSurface(tab, Modifier.weight(1f))
        } else {
            SessionOutputList(tab, appActive, state, followTail, { followTail = true }, manualScroll, Modifier.weight(1f))
            if (!tab.exited && !appActive) SessionInputBar(tab)
        }
    }
}

@Composable
private fun SessionToolbar(
    tab: TerminalTab, raw: Boolean, appActive: Boolean, followTail: Boolean,
    toTail: () -> Unit, openApp: () -> Unit, close: () -> Unit, windowMenu: (@Composable () -> Unit)?,
) {
    BoxWithConstraints(Modifier.fillMaxWidth().background(MaterialTheme.colorScheme.surfaceContainerLow)
        .padding(start = 12.dp, end = 4.dp)) {
        val compact = maxWidth < if (windowMenu == null) 400.dp else 500.dp
        val modeTitle = if (appActive) "打开终端应用" else if (raw) "命令块" else "终端"
        val switchMode = { if (appActive || tab.running && !raw) openApp() else tab.rawMode = !raw }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(tab.directory, Modifier.weight(1f), fontFamily = FontFamily.Monospace, maxLines = 1,
                overflow = TextOverflow.Ellipsis, color = MaterialTheme.colorScheme.onSurfaceVariant)
            if (compact) {
                ToolbarMenuButton(button = { open ->
                    TextButton(onClick = open) { Text("操作") }
                }) { dismiss ->
                    if (!raw && !followTail) DropdownMenuItem(text = { Text("回到最新") },
                        onClick = { dismiss(); toTail() })
                    DropdownMenuItem(text = { Text(modeTitle) }, enabled = !tab.exited,
                        onClick = { dismiss(); switchMode() })
                    DropdownMenuItem(text = { Text("关闭标签") }, onClick = { dismiss(); close() })
                }
            } else {
                if (!raw && !followTail) TextButton(onClick = { toTail() }) { Text("回到最新") }
                TextButton(onClick = switchMode, enabled = !tab.exited) { Text(modeTitle) }
                TextButton(onClick = close) { Text("关闭") }
            }
            windowMenu?.invoke()
        }
    }
}

@Composable
private fun SessionOutputList(
    tab: TerminalTab, appActive: Boolean, state: LazyListState, followTail: Boolean,
    toTail: () -> Unit, scroll: NestedScrollConnection, modifier: Modifier,
) {
    var outputHeight by remember { mutableIntStateOf(0) }
    val lastBlock = tab.blocks.lastOrNull()
    LaunchedEffect(state) {
        snapshotFlow {
            state.layoutInfo.totalItemsCount > 0 && !state.isScrollInProgress && !state.canScrollForward
        }.collect { atTail ->
            if (atTail) toTail()
        }
    }
    LaunchedEffect(lastBlock, followTail, outputHeight) {
        if (followTail) snapshotFlow { lastBlock?.outputRevision to lastBlock?.code }.collect {
            withFrameNanos { }
            if (tab.blocks.isNotEmpty()) state.requestScrollToItem(tab.blocks.size)
        }
    }
    val fontPx = gridFontPixels()
    val measure = remember(fontPx) { TerminalGrid.renderer(fontPx) }
    var viewport by remember { mutableStateOf(IntSize.Zero) }
    LaunchedEffect(viewport, measure, appActive) {
        if (!appActive) TerminalGrid.resize(tab, measure, viewport.width, viewport.height)
    }
    Column(
        modifier.fillMaxWidth().onSizeChanged { viewport = it },
    ) {
        LazyColumn(
            Modifier.weight(1f).fillMaxWidth().nestedScroll(scroll).onSizeChanged { outputHeight = it.height },
            state = state, contentPadding = PaddingValues(12.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            if (tab.blocks.isEmpty()) item {
                Text(if (tab.ready) "输入第一条 Bash 命令" else if (tab.exited) "会话已结束" else "正在启动 Bash",
                    Modifier.padding(8.dp), color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            items(tab.blocks, key = { it.id }) { block -> BlockCard(block) }
            if (tab.blocks.isNotEmpty()) item(key = "output-tail") { Spacer(Modifier.height(1.dp)) }
        }
        SessionStatusBar(tab)
    }
}

@Composable
private fun SessionStatusBar(tab: TerminalTab) {
    tab.statusLine?.let { CommandStatus(it) }
}

@Composable
private fun SessionInputBar(tab: TerminalTab) {
    val running = tab.running
    Row(Modifier.fillMaxWidth().padding(12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalAlignment = Alignment.CenterVertically) {
        key(running) {
            OutlinedTextField(
                shape = MaterialTheme.shapes.large,
                value = if (running) tab.replyDraft else tab.draft,
                onValueChange = {
                    if (it.length <= 16_384) {
                        if (running) tab.replyDraft = it else if (tab.ready) tab.draft = it
                    }
                },
                modifier = Modifier.weight(1f).onPreviewKeyEvent { event ->
                    val key = event.nativeKeyEvent
                    if (tab.running && (key.keyCode == KeyEvent.KEYCODE_ENTER ||
                            key.keyCode == KeyEvent.KEYCODE_NUMPAD_ENTER)
                    ) {
                        if (key.action == KeyEvent.ACTION_DOWN && key.repeatCount == 0) tab.sendReply()
                        true
                    } else false
                },
                label = { Text(if (running) "进程输入" else "Bash 命令") },
                singleLine = running,
                maxLines = if (running) 1 else 5,
                enabled = tab.ready || running,
                keyboardOptions = if (running) KeyboardOptions(autoCorrectEnabled = false, imeAction = ImeAction.Send)
                    else KeyboardOptions.Default,
                keyboardActions = KeyboardActions(onSend = { tab.sendReply() }),
                textStyle = LocalTextStyle.current.copy(fontFamily = FontFamily.Monospace),
            )
        }
        if (running) {
            Button(onClick = tab::sendReply) { Text("发送") }
            FilledTonalButton(onClick = { tab.input(byteArrayOf(3)) },
                enabled = tab.running) {
                Text("Ctrl+C")
            }
        } else {
            Button(onClick = tab::submit, enabled = tab.ready && tab.draft.isNotBlank()) { Text("运行") }
        }
    }
}

private val progressStatus = Regex("""(.+\[\s*([0-9]{1,3})%\])(?:\s+\[[ .#\u2580-\u259f]*\])?""")

@Composable
private fun CommandStatus(status: String) {
    val progress = remember(status) { progressStatus.matchEntire(status) }
    Row(
        Modifier.fillMaxWidth().background(MaterialTheme.colorScheme.secondaryContainer)
            .padding(horizontal = 16.dp, vertical = 6.dp),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(progress?.groupValues?.get(1) ?: status,
            if (progress == null) Modifier.weight(1f) else Modifier.widthIn(max = 180.dp),
            color = MaterialTheme.colorScheme.onSecondaryContainer,
            fontFamily = FontFamily.Monospace, maxLines = 1, overflow = TextOverflow.Ellipsis)
        if (progress != null) {
            val fraction = progress.groupValues[2].toInt().coerceIn(0, 100) / 100f
            LinearProgressIndicator(progress = { fraction }, modifier = Modifier.weight(1f))
        }
    }
}

@Composable
private fun Shortcut(label: String, key: Int, tab: TerminalTab) {
    TextButton(onClick = { tab.key(key) }) { Text(label) }
}

@Composable
private fun BlockCard(block: CommandBlock) {
    val clipboard = LocalClipboardManager.current
    val finished = block.code != null
    val initial = remember(block, finished) { block.sections() }
    val output = if (finished) initial else produceState(initial, block) {
        snapshotFlow { block.outputRevision }.collect {
            withFrameNanos { }
            value = block.sections()
        }
    }.value
    Card(shape = MaterialTheme.shapes.large,
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainerLow)) {
        Column(Modifier.fillMaxWidth().padding(12.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                SelectionContainer(Modifier.weight(1f)) {
                    Text(block.command, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.SemiBold)
                }
                val code = block.code
                Text(if (code == null) "运行中" else "退出 $code", fontSize = 12.sp,
                    color = if (code != null && code != 0) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.primary)
            }
            if (output.isNotEmpty()) {
                SelectionContainer(Modifier.padding(top = 8.dp)) {
                    Column {
                        output.forEachIndexed { i, section ->
                            BlockSection(section, i != output.lastIndex)
                        }
                    }
                }
            }
            if (block.truncated) Text("命令块输出已截断。", color = MaterialTheme.colorScheme.onSurfaceVariant)
            Row {
                TextButton(onClick = { clipboard.setText(AnnotatedString(block.command)) }) { Text("复制命令") }
                if (output.isNotEmpty()) TextButton(onClick = {
                    clipboard.setText(AnnotatedString(block.lines.joinToString("") { it.text }))
                }) { Text("复制输出") }
            }
        }
    }
}

@Composable
private fun FileActions(runtime: RuntimeEnvironment, notices: SnackbarHostState, visible: Boolean) {
    val context = LocalContext.current
    val exchange = remember(runtime) { FileExchange(context.contentResolver, runtime.home) }
    val root = when (runtime) {
        is WineRuntime -> "D:"
        is UmlEnvironment -> "/host"
        else -> "~"
    }
    val scope = rememberCoroutineScope()
    var browse by rememberSaveable { mutableStateOf(false) }
    var exportPath by rememberSaveable { mutableStateOf(arrayListOf<String>()) }
    var transfer by remember { mutableStateOf<kotlinx.coroutines.Job?>(null) }

    fun launchTransfer(action: suspend () -> String) {
        if (transfer != null) return
        val job = scope.launch(start = CoroutineStart.LAZY) {
            val result = try {
                action()
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                error.localizedMessage ?: "无法完成文件传输"
            } finally {
                transfer = null
            }
            notices.showSnackbar(result)
        }
        transfer = job
        job.start()
    }

    val importPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) launchTransfer {
            val imported = exchange.import(uri)
            "已导入 ${imported.replaceFirst("~", root)}"
        }
    }
    val exportPicker = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/octet-stream")) { uri ->
        val path = exportPath.toList()
        if (uri != null && path.isNotEmpty()) launchTransfer {
            exchange.export(path, uri)
            "已导出 ${path.last()}"
        }
    }
    if (visible) ToolbarMenuButton(button = { open ->
        TextButton(onClick = open) { Text("文件") }
    }) { dismiss ->
        if (transfer != null) {
            DropdownMenuItem(text = { Text("取消传输") }, onClick = { dismiss(); transfer?.cancel() })
        } else {
            DropdownMenuItem(text = { Text("导入到 $root/Downloads") }, onClick = {
                dismiss(); importPicker.launch(arrayOf("*/*"))
            })
            DropdownMenuItem(text = { Text(if (root == "~") "从主目录导出" else "从 $root 导出") }, onClick = { dismiss(); browse = true })
        }
    }
    if (browse) HomePicker(exchange, root, close = { browse = false }) { path ->
        exportPath = ArrayList(path)
        browse = false
        exportPicker.launch(path.last())
    }
}

@Composable
private fun HomePicker(exchange: FileExchange, root: String, close: () -> Unit, choose: (List<String>) -> Unit) {
    var path by rememberSaveable { mutableStateOf(arrayListOf<String>()) }
    var entries by remember { mutableStateOf<List<Pair<String, Boolean>>>(emptyList()) }
    var failure by remember { mutableStateOf<String?>(null) }
    LaunchedEffect(path) {
        entries = emptyList()
        failure = null
        try {
            entries = withContext(Dispatchers.IO) { exchange.list(path) }
        } catch (error: CancellationException) {
            throw error
        } catch (_: Exception) {
            failure = "无法打开这个目录"
        }
    }
    AlertDialog(
        onDismissRequest = close,
        title = { Text("$root/${path.joinToString("/")}", fontFamily = FontFamily.Monospace) },
        text = {
            LazyColumn(Modifier.heightIn(max = 340.dp)) {
                if (path.isNotEmpty()) item {
                    TextButton(onClick = { path = ArrayList(path.dropLast(1)) }) { Text("上一级") }
                }
                failure?.let { message -> item { Text(message) } }
                items(entries, key = { it.first }) { (name, directory) ->
                    TextButton(onClick = {
                        if (directory) path = ArrayList(path + name)
                        else choose(path + name)
                    }, modifier = Modifier.fillMaxWidth()) { Text(if (directory) "$name/" else name) }
                }
            }
        },
        confirmButton = { TextButton(onClick = close) { Text("取消") } },
    )
}

private val outputStyles = android.util.LruCache<Int, SpanStyle>(64)

private fun Output.spanStyle(): SpanStyle {
    val key = (foreground?.and(0xffffff) ?: 0x1000000) or (if (bold) 0x2000000 else 0)
    outputStyles.get(key)?.let { return it }
    val color = foreground?.let { Color(it or 0xff000000.toInt()) } ?: Color.Unspecified
    return SpanStyle(color = color, fontWeight = if (bold) FontWeight.Bold else null)
        .also { outputStyles.put(key, it) }
}

@Composable
private fun BlockSection(section: CommandBlock.Section, continues: Boolean) {
    val annotated = remember(section) {
        section.annotated ?: buildAnnotatedString {
            section.runs.forEach { line ->
                if (line.foreground == null && !line.bold) append(line.text)
                else {
                    withStyle(line.spanStyle()) { append(line.text) }
                }
            }
        }.also { section.annotated = it }
    }
    // Keep the LF selectable, but let the next section occupy its final empty row.
    val lastTop = remember(section) { intArrayOf(0) }
    Text(annotated, fontFamily = FontFamily.Monospace, fontSize = LocalTerminalSize.current.blockSp.sp,
        softWrap = true, onTextLayout = { lastTop[0] = it.getLineTop(it.lineCount - 1).toInt() },
        modifier = Modifier.layout { measurable, constraints ->
            val text = measurable.measure(constraints)
            val height = if (continues && lastTop[0] > 0) lastTop[0] else text.height
            layout(text.width, height) { text.place(0, 0) }
        })
}
