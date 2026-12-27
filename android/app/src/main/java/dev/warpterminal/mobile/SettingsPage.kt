package dev.warpterminal.mobile

import android.os.Build
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.*
import androidx.compose.material.icons.automirrored.filled.List
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch

private enum class Section(val label: String, val icon: ImageVector) {
    Appearance("外观与输入", Icons.Default.Edit),
    Linux("运行环境", Icons.Default.Home),
    Wine("Wine 扩展", Icons.Default.Build),
    Resources("资源与磁盘", Icons.Default.Build),
    Ports("端口映射", Icons.Default.Share),
    Gpu("图形与显示", Icons.Default.PlayArrow),
    Apps("应用启动", Icons.AutoMirrored.Filled.List),
    About("关于", Icons.Default.Info),
}

@Composable
internal fun SectionTitle(text: String) {
    Text(text, Modifier.padding(start = 16.dp, top = 16.dp, bottom = 12.dp),
        style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.primary)
}

@Composable
private fun Notice(text: String, error: Boolean = false) {
    Text(text, Modifier.padding(horizontal = 16.dp, vertical = 8.dp), style = MaterialTheme.typography.bodyMedium,
        color = if (error) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurfaceVariant)
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun SettingsPage(service: TerminalService, apps: List<LinuxApp>?, scanFailed: Boolean, retry: () -> Unit,
    appearance: Appearance, change: (Appearance) -> Unit, installGraphics: () -> Unit,
    openWineAddons: Boolean, start: (android.content.Intent) -> Unit,
    installSudo: () -> Unit, shutdownUml: () -> Unit) {
    val backend = service.backendChoice
    val sections = Section.entries.filter {
        when (it) {
            Section.Resources, Section.Ports -> backend == LinuxBackendChoice.UML
            Section.Wine -> backend == LinuxBackendChoice.WINE
            Section.Apps -> backend == LinuxBackendChoice.TAWCROOT
            Section.Gpu -> backend != null && backend != LinuxBackendChoice.WINE
            Section.Linux -> backend != null
            else -> true
        }
    }
    var section by rememberSaveable { mutableStateOf(if (openWineAddons) Section.Wine else Section.Appearance) }
    val current = section.takeIf { it in sections } ?: Section.Appearance
    val drawer = rememberDrawerState(DrawerValue.Closed)
    val scope = rememberCoroutineScope()
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val wide = maxWidth >= 760.dp
        fun close() {
            if (!wide && drawer.isOpen) scope.launch { drawer.close() } else service.settingsOpen = false
        }
        BackHandler { close() }
        @Composable fun categories() {
            Column(Modifier.verticalScroll(rememberScrollState()).padding(horizontal = 12.dp, vertical = 8.dp)) {
                Row(Modifier.heightIn(min = 56.dp), verticalAlignment = Alignment.CenterVertically) {
                    IconButton(onClick = ::close) { Glyph(Symbol.Back, if (wide) "返回" else "关闭分类") }
                    Text("设置", style = MaterialTheme.typography.titleLarge)
                }
                Spacer(Modifier.height(12.dp))
                sections.forEach { item ->
                    NavigationDrawerItem(label = { Text(item.label) }, selected = item == current,
                        icon = { Icon(item.icon, contentDescription = null) },
                        onClick = { section = item; if (!wide) scope.launch { drawer.close() } })
                }
            }
        }
        @Composable fun page() {
            Column(Modifier.fillMaxSize(), horizontalAlignment = Alignment.CenterHorizontally) {
                TopAppBar(title = { Text(current.label) }, windowInsets = WindowInsets(0),
                    navigationIcon = { if (!wide) IconButton(onClick = ::close) { Glyph(Symbol.Back, "返回") } },
                    actions = {
                        if (!wide) IconButton(onClick = { scope.launch { drawer.open() } }) {
                            Icon(Icons.Default.Menu, "设置分类")
                        }
                    })
                key(current, backend) {
                    Column(Modifier.widthIn(max = 720.dp).fillMaxWidth().weight(1f)
                        .verticalScroll(rememberScrollState()).padding(bottom = 24.dp)) {
                        when (current) {
                            Section.Appearance -> AppearanceControls(appearance, change)
                            Section.Linux -> EnvironmentSettings(service, installGraphics, installSudo, shutdownUml)
                            Section.Wine -> WineAddonSettings(service, start)
                            Section.Resources -> ResourceSettings(service, shutdownUml)
                            Section.Ports -> PortSettings(service, shutdownUml)
                            Section.Gpu -> DisplaySettings(service, shutdownUml)
                            Section.Apps -> AppSettings(service.graphics, apps, scanFailed, retry)
                            Section.About -> {
                                ListItem(headlineContent = { Text("Mobile Terminal") },
                                    supportingContent = { Text("版本 ${BuildConfig.VERSION_NAME}") })
                                ListItem(headlineContent = { Text("Android ${Build.VERSION.RELEASE}") },
                                    supportingContent = { Text("API ${Build.VERSION.SDK_INT} · ${Build.SUPPORTED_ABIS.first()}") })
                            }
                        }
                    }
                }
            }
        }
        if (wide) {
            PermanentNavigationDrawer(drawerContent = {
                PermanentDrawerSheet(Modifier.width(248.dp), windowInsets = WindowInsets(0),
                    drawerContainerColor = MaterialTheme.colorScheme.surfaceContainerLow) { categories() }
            }) { page() }
        } else {
            ModalNavigationDrawer(drawerState = drawer, drawerContent = {
                ModalDrawerSheet(windowInsets = WindowInsets(0)) { categories() }
            }) { page() }
        }
    }
}

@Composable
private fun EnvironmentSettings(service: TerminalService, installGraphics: () -> Unit,
    installSudo: () -> Unit, shutdownUml: () -> Unit) {
    val graphics = service.graphics
    var target by rememberSaveable { mutableStateOf<LinuxBackendChoice?>(null) }
    target?.let { backend ->
        AlertDialog(onDismissRequest = { target = null }, title = { Text("切换到 ${backend.label}？") },
            text = { Text("切换将关闭当前会话及服务。请先保存工作，各环境的文件将分别保留。") },
            confirmButton = { TextButton(onClick = { target = null; service.closeAndSwitch(backend) }) { Text("关闭并切换") } },
            dismissButton = { TextButton(onClick = { target = null }) { Text("取消") } })
    }
    SectionTitle("默认环境")
    for (item in LinuxBackendChoice.entries) {
        val selected = service.backendChoice == item
        val supported = item != LinuxBackendChoice.UML || umlSupported()
        val enabled = supported && service.pendingBackend == null && service.installation !is Installation.Working
        ListItem(headlineContent = { Text(item.label) },
            supportingContent = { Text(when {
                !supported -> "此设备不支持 UML"
                item == LinuxBackendChoice.UML -> "独立内核与 Docker"
                item == LinuxBackendChoice.WINE -> "Windows 应用 · 切换环境后继续运行"
                else -> "共享 Android 内核"
            }) },
            leadingContent = { RadioButton(selected, onClick = null, enabled = enabled) },
            modifier = Modifier.selectable(selected, enabled, Role.RadioButton) {
                if (!selected) {
                    if (service.tabs.any { !it.exited } || graphics.linuxCount > 0 || service.uml.running()) target = item
                    else service.switchBackend(item)
                }
            })
    }
    service.pendingBackend?.let {
        Notice("正在切换至 ${it.label}")
        TextButton(onClick = service::cancelSwitch, modifier = Modifier.padding(horizontal = 8.dp)) { Text("取消切换") }
    }
    service.backendSwitchError?.let { Notice(it, true) }
    HorizontalDivider(Modifier.padding(horizontal = 16.dp))
    if (service.installation != Installation.Ready) {
        TextButton(onClick = { service.settingsOpen = false }, modifier = Modifier.padding(horizontal = 8.dp)) { Text("返回安装页") }
    } else if (service.backendChoice == LinuxBackendChoice.UML) {
        val uml = service.uml
        ListItem(headlineContent = { Text(if (uml.running()) "UML 正在运行" else "UML 已关机") },
            supportingContent = { Text("${uml.resources.cpus} 核 · ${uml.resources.memoryMiB} MiB · ${uml.resources.diskGiB} GiB 磁盘") })
        if (uml.running()) ShutdownAction(service, shutdownUml)
    } else if (service.backendChoice == LinuxBackendChoice.WINE) {
        Notice("Wine 10.10 · Box64 0.4.4 · XWayland 或原生 Wayland。切换到 Debian 后，Windows 应用继续在后台运行。")
    } else {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            if (service.needsSudo) OutlinedButton(onClick = installSudo, enabled = !service.installingSudo) {
                Text(if (service.installingSudo) "正在安装 sudo" else "安装 sudo")
            }
            service.sudoInstallError?.let { Notice(it, true) }
            FilledTonalButton(onClick = installGraphics, enabled = graphics.installStatus == null) { Text("安装图形应用与中文字体") }
            graphics.installStatus?.let { Text(it); LinearProgressIndicator(Modifier.fillMaxWidth()) }
            graphics.installError?.let { Notice(it, true) }
        }
    }
}

@Composable
private fun ShutdownAction(service: TerminalService, shutdown: () -> Unit) {
    val state = service.shutdownState
    val windows = service.graphics.linuxCount
    if (state.pending) {
        LinearProgressIndicator(Modifier.fillMaxWidth().padding(horizontal = 16.dp))
        Notice(state.message)
    } else if (windows > 0) {
        Notice("还有 $windows 个图形窗口。$UML_CLOSE_WINDOWS")
    } else if (state != UmlShutdown.IDLE && state != UmlShutdown.WINDOWS) {
        Notice(state.message, true)
    }
    OutlinedButton(onClick = shutdown, enabled = !state.pending && windows == 0,
        modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
        Text(if (state.pending) "正在关闭 UML…" else "正常关闭 UML")
    }
}

@Composable
private fun ResourceSettings(service: TerminalService, shutdown: () -> Unit) {
    val uml = service.uml
    val editable = service.installation !is Installation.Working && service.pendingBackend == null
    SectionTitle("UML 资源")
    SwitchSetting("使用 systemd 启动", uml.systemd, editable && !uml.running(),
        "需要新版 UML 镜像，关闭后使用精简启动。", uml::setSystemdWhileStopped)
    Column(Modifier.padding(horizontal = 16.dp)) {
        UmlResourceFields(uml, editable) { value ->
            if (!uml.running()) {
                Button(enabled = editable && value != null && value != uml.resources,
                    onClick = { value?.let(uml::setResourcesWhileStopped) }) { Text("保存并在下次启动时应用") }
            }
        }
    }
    if (uml.running()) ShutdownAction(service, shutdown)
}

@Composable
private fun PortSettings(service: TerminalService, shutdown: () -> Unit) {
    val uml = service.uml
    val ports = uml.ports
    val editable = !uml.running() && service.installation !is Installation.Working && service.pendingBackend == null
    var editing by rememberSaveable { mutableStateOf<Int?>(null) }
    var deleting by rememberSaveable { mutableStateOf<Int?>(null) }
    SectionTitle("Android 本机 → UML · TCP")
    Notice("本机应用可通过 127.0.0.1 访问映射端口。请让 Debian 服务监听 10.0.2.15 或 0.0.0.0。")
    if (uml.running()) {
        Notice("关闭 UML 后可修改规则，下次启动时生效。")
        ShutdownAction(service, shutdown)
    }
    ports.forEach { port ->
        val bound = uml.boundPorts
        val failed = port.enabled && bound != null && port.host !in bound
        val state = when {
            !port.enabled -> "已停用"
            failed -> "监听失败，请检查端口是否被占用"
            bound != null -> "正在监听"
            else -> "下次启动时启用"
        }
        ListItem(headlineContent = { Text("${UmlPort.LOOPBACK}:${port.host} → ${UmlPort.GUEST_IP}:${port.guest}") },
            supportingContent = { Text(state, color = if (failed) MaterialTheme.colorScheme.error else LocalContentColor.current) },
            trailingContent = {
                Switch(checked = port.enabled, enabled = editable, onCheckedChange = { enabled ->
                    uml.setPortsWhileStopped(ports.map { if (it == port) it.copy(enabled = enabled) else it })
                }, modifier = Modifier.semantics { contentDescription = "启用端口 ${port.host}" })
            })
        if (editable) Row(Modifier.padding(horizontal = 8.dp)) {
            TextButton(onClick = { editing = port.host }) { Text("编辑") }
            TextButton(onClick = { deleting = port.host }) { Text("删除", color = MaterialTheme.colorScheme.error) }
        }
        HorizontalDivider()
    }
    if (!editable) return
    if (ports.size == UmlPort.LIMIT) Notice("最多可保存 ${UmlPort.LIMIT} 条规则。")
    else Button({ editing = 0 }, Modifier.padding(16.dp)) {
        Icon(Icons.Default.Add, null)
        Spacer(Modifier.width(8.dp))
        Text("添加映射")
    }
    editing?.let { host ->
        val old = ports.find { it.host == host }
        PortEditor(old, ports, { editing = null }) { updated ->
            uml.setPortsWhileStopped(if (old == null) ports + updated else ports.map { if (it == old) updated else it })
            editing = null
        }
    }
    deleting?.let { host ->
        AlertDialog(onDismissRequest = { deleting = null }, title = { Text("删除端口 $host 的映射？") },
            confirmButton = { TextButton(onClick = {
                uml.setPortsWhileStopped(ports.filterNot { it.host == host })
                deleting = null
            }) { Text("删除") } }, dismissButton = { TextButton({ deleting = null }) { Text("取消") } })
    }
}

@Composable
private fun PortEditor(old: UmlPort?, ports: List<UmlPort>, dismiss: () -> Unit, save: (UmlPort) -> Unit) {
    var host by rememberSaveable(old?.host) { mutableStateOf(old?.host?.toString().orEmpty()) }
    var guest by rememberSaveable(old?.host) { mutableStateOf(old?.guest?.toString().orEmpty()) }
    val h = host.toIntOrNull() ?: 0
    val g = guest.toIntOrNull() ?: 0
    val duplicate = ports.any { it.host == h && it != old }
    val validHost = h in UmlPort.HOST_RANGE && !duplicate
    val validGuest = g in UmlPort.GUEST_RANGE
    val numbers = KeyboardOptions(keyboardType = KeyboardType.Number)
    AlertDialog(onDismissRequest = dismiss, title = { Text(if (old == null) "添加映射" else "编辑映射") }, text = {
        Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            OutlinedTextField(host, { if (it.length <= 5 && it.all(Char::isDigit)) host = it },
                label = { Text("Android 端口") }, singleLine = true, keyboardOptions = numbers,
                isError = host.isNotEmpty() && !validHost,
                supportingText = { Text(if (duplicate) "此端口已有规则" else "1024–65535") })
            OutlinedTextField(guest, { if (it.length <= 5 && it.all(Char::isDigit)) guest = it },
                label = { Text("UML 端口") }, singleLine = true, keyboardOptions = numbers,
                isError = guest.isNotEmpty() && !validGuest, supportingText = { Text("1–65535") })
        }
    }, confirmButton = {
        TextButton({ save(UmlPort(h, g, old?.enabled ?: true)) }, enabled = validHost && validGuest) { Text("保存") }
    }, dismissButton = { TextButton(dismiss) { Text("取消") } })
}

@Composable
private fun DisplaySettings(service: TerminalService, shutdown: () -> Unit) {
    val graphics = service.graphics
    val gpu = graphics.acceleration
    if (service.backendChoice == LinuxBackendChoice.UML) {
        val uml = service.uml
        val editable = !uml.running() && service.installation !is Installation.Working
        SectionTitle("显示协议")
        ChoiceBar(listOf(true, false), uml.nativeWayland, { if (it) "Wayland" else "X11 兼容" },
            editable, uml::setWaylandWhileStopped)
        SwitchSetting("硬件缓冲区直显", uml.directDisplay, editable, change = uml::setDirectDisplayWhileStopped)
        SwitchSetting("客体 Vulkan ICD", uml.vulkanIcd, editable, "允许客体提交 GPU 命令，仅用于可信环境。",
            uml::setVulkanWhileStopped)
        if (uml.running()) {
            Notice("关闭 UML 后可更改显示协议与加速设置。")
            ShutdownAction(service, shutdown)
        }
        HorizontalDivider(Modifier.padding(horizontal = 16.dp))
        SwitchSetting("UML 前台常亮", uml.keepScreenOn, change = uml::changeKeepScreenOn)
    } else {
        SwitchSetting("自动硬件加速", gpu.automatic, detail = "关闭后新应用使用软件渲染。",
            change = graphics::setAutomaticGraphics)
        if (gpu.automatic && gpu.potentialAdreno) {
            for (path in GpuPath.entries) {
                val result = gpu.result(path)
                ListItem(headlineContent = { Text(path.label) }, trailingContent = {
                    Text(when {
                        gpu.running == path -> "检测中"
                        result == null -> "未检测"
                        result.hardware -> "硬件加速"
                        else -> "软件渲染"
                    })
                })
            }
            TextButton(onClick = { graphics.detectGraphics(includeChromium = true, retry = true) },
                enabled = gpu.running == null && service.installation == Installation.Ready,
                modifier = Modifier.padding(horizontal = 8.dp)) { Text("重新检测") }
        }
    }
}

@Composable
private fun AppSettings(graphics: GraphicsSessions, apps: List<LinuxApp>?, failed: Boolean, retry: () -> Unit) {
    val prefs = graphics.launchPreferences
    SectionTitle("Chromium 渲染方式")
    Box(Modifier.padding(horizontal = 16.dp)) {
        Column { RenderingOptions(graphics.acceleration, prefs.chromium, prefs::setRendering) }
    }
    HorizontalDivider(Modifier.padding(horizontal = 16.dp))
    SectionTitle("已允许兼容启动")
    val allowed = apps.orEmpty().filter { it.confirmLaunch && prefs.approved(it) }.distinctLaunchers()
    when {
        failed -> TextButton(onClick = retry) { Text("重新读取应用") }
        apps == null -> LinearProgressIndicator(Modifier.fillMaxWidth())
        allowed.isEmpty() -> Notice("暂无已授权应用")
        else -> allowed.forEach { app ->
            ListItem(headlineContent = { Text(app.displayName) }, trailingContent = {
                TextButton(onClick = { prefs.rememberChoice(app, false) }) { Text("恢复询问") }
            })
        }
    }
}
