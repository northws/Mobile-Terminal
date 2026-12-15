package dev.warpterminal.mobile

import android.os.Build
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp

private enum class Section(val label: String) {
    Appearance("外观"), Gpu("硬件加速"), Chromium("Chromium"), Electron("Electron 应用"), Linux("Linux 环境"), About("关于"),
}

@Composable
internal fun SettingsPage(service: TerminalService, apps: List<LinuxApp>?, scanFailed: Boolean, retry: () -> Unit,
    appearance: Appearance, change: (Appearance) -> Unit, installGraphics: () -> Unit,
    installSudo: () -> Unit, shutdownUml: () -> Unit) {
    val graphics = service.graphics
    val gpu = graphics.acceleration
    val prefs = graphics.launchPreferences
    var confirmSwitch by rememberSaveable { mutableStateOf<LinuxBackendChoice?>(null) }
    confirmSwitch?.let { target ->
        AlertDialog(
            onDismissRequest = { confirmSwitch = null },
            title = { Text("切换到 ${target.label}？") },
            text = {
                Text(if (service.uml.running()) "将关闭 UML 和 Docker，保留磁盘。请先保存工作并关闭图形窗口。"
                    else "将关闭空闲的 Bash 会话。请先保存工作并关闭图形窗口。")
            },
            confirmButton = { TextButton(onClick = {
                confirmSwitch = null
                service.closeAndSwitch(target)
            }) { Text("关闭会话并切换") } },
            dismissButton = { TextButton(onClick = { confirmSwitch = null }) { Text("取消") } },
        )
    }
    var section by rememberSaveable { mutableStateOf<Section?>(null) }
    BoxWithConstraints(Modifier.fillMaxSize().padding(horizontal = 16.dp, vertical = 8.dp)) {
        val wide = maxWidth >= 620.dp
        val current = section ?: Section.Appearance
        fun back() {
            if (!wide && section != null) section = null else service.settingsOpen = false
        }
        BackHandler { back() }
        Column(Modifier.widthIn(max = 980.dp).fillMaxSize().align(Alignment.TopCenter)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                IconButton(onClick = ::back) { Glyph(Symbol.Back, "返回") }
                Text(if (wide || section == null) "设置" else current.label, style = MaterialTheme.typography.titleLarge)
            }
            Spacer(Modifier.height(8.dp))
            Row(Modifier.fillMaxWidth().weight(1f), horizontalArrangement = Arrangement.spacedBy(16.dp)) {
                if (wide || section == null) GlassPanel(if (wide) Modifier.width(196.dp) else Modifier.fillMaxWidth()) {
                    Column(Modifier.verticalScroll(rememberScrollState()).padding(8.dp)) {
                        Section.entries.forEach { item ->
                            Surface(modifier = Modifier.fillMaxWidth(), shape = MaterialTheme.shapes.medium,
                                color = if (wide && current == item) MaterialTheme.colorScheme.secondaryContainer
                                    else androidx.compose.ui.graphics.Color.Transparent) {
                                Row(Modifier.clickable(role = Role.Button) { section = item }.padding(16.dp),
                                    verticalAlignment = Alignment.CenterVertically) {
                                    Text(item.label, Modifier.weight(1f))
                                    if (!wide) Text("›", color = MaterialTheme.colorScheme.primary)
                                }
                            }
                        }
                    }
                }
                if (wide || section != null) key(current) {
                    GlassPanel(Modifier.weight(1f)) {
                        Column(Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(20.dp),
                            verticalArrangement = Arrangement.spacedBy(12.dp)) {
                            if (wide) Text(current.label, style = MaterialTheme.typography.titleLarge)
                            when (current) {
                                Section.Appearance -> AppearanceControls(appearance, change)
                                Section.Gpu -> {
                                    if (service.backendChoice == LinuxBackendChoice.UML) {
                                        Text("UML 显示模式", style = MaterialTheme.typography.titleMedium)
                                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                            for (native in listOf(true, false)) {
                                                FilterChip(selected = service.uml.nativeWayland == native,
                                                    onClick = { service.uml.setWaylandWhileStopped(native) },
                                                    enabled = !service.uml.running(),
                                                    label = { Text(if (native) "原生 Wayland" else "X11 兼容") })
                                            }
                                        }
                                        Text("关机后可切换。请仅运行可信的客体程序。")
                                        if (service.uml.nativeWayland) {
                                            Text("Mousepad、Chromium 和 Electron 通过 Waypipe 连接 TAWC 合成器，不启动 Xwayland。普通入口使用软件绘制。GPU 入口优先导入 Android 渲染缓冲，失败时通过共享内存传输。")
                                            Text("先从程序坞打开一个图形应用，再用 uml-wayland 程序名 启动其他 Wayland 客户端。旧磁盘需先离线升级。")
                                        }
                                        Text("VirGL 加速（实验性）", style = MaterialTheme.typography.titleMedium)
                                        Text("在程序坞点击「VirGL 加速」，为当前 UML 会话启动 Android 渲染器。仅运行可信程序。关机后服务自动退出。")
                                        Text("新磁盘可直接点击「Chromium GPU」或「Electron GPU」验证 WebGL。普通入口仍使用软件合成。")
                                        Text("终端用 uml-gpu --check 检测 Adreno。原生窗口用 uml-wayland uml-gpu 程序名。")
                                        FilterChip(selected = service.uml.vulkanIcd,
                                            onClick = { service.uml.setVulkanWhileStopped(!service.uml.vulkanIcd) },
                                            enabled = !service.uml.running(),
                                            label = { Text("客体 Vulkan ICD（实验性，关机后可切换）") })
                                        Text("启用后客体可向 Android 驱动提交着色器和命令，仅限可信环境。启动 VirGL 后用 uml-gpu --vulkan uml-vk-dispatch 测试系统驱动，或把 --vulkan 改为 --turnip 测试 Mesa KGSL。原生窗口用 uml-wayland uml-gpu --turnip uml-vk-window 测试。RGBA8 窗口优先通过硬件缓冲区呈现，创建时不兼容会改用共享内存。")
                                        FilterChip(selected = service.uml.directDisplay,
                                            onClick = { service.uml.setDirectDisplayWhileStopped(!service.uml.directDisplay) },
                                            enabled = !service.uml.running(),
                                            label = { Text("AHardwareBuffer 直显（关机后可切换）") })
                                        service.uml.presentation?.let { Text("最近呈现  $it") }
                                        service.uml.gpuDriver?.let { Text("宿主驱动  $it") }
                                        Text("旧版磁盘可在启用 VirGL 后按构建说明离线安装工具。独立 Adreno GLES 示例只检测 Android 绘制。")
                                    } else {
                                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                            FilterChip(gpu.automatic, { graphics.setAutomaticGraphics(true) }, { Text("自动检测") })
                                            FilterChip(!gpu.automatic, { graphics.setAutomaticGraphics(false) }, { Text("强制软件渲染") })
                                        }
                                        Text("渲染设置对新启动的进程生效。", style = MaterialTheme.typography.bodySmall)
                                        for (path in GpuPath.entries) GpuStatus(gpu, path)
                                        if (gpu.automatic && gpu.potentialAdreno) {
                                            TextButton(onClick = { graphics.detectGraphics(includeChromium = true, retry = true) },
                                                enabled = gpu.running == null && service.installation == Installation.Ready) { Text("重新检测") }
                                        }
                                    }
                                }
                                Section.Chromium -> {
                                    if (service.backendChoice == LinuxBackendChoice.UML) {
                                        Text(if (service.uml.nativeWayland) "Chromium 使用原生 Wayland。GPU 入口单独启用 ANGLE 和 VirGL。"
                                            else "Chromium 使用 X11 软件渲染，GPU 入口单独启用 VirGL。")
                                    } else {
                                        GpuStatus(gpu, GpuPath.CHROMIUM)
                                        Text("默认渲染方式", style = MaterialTheme.typography.titleMedium)
                                        RenderingOptions(gpu, prefs.chromium, prefs::setRendering)
                                        HorizontalDivider(color = glassEdge())
                                        CompatibilityList(apps?.filter { it.isDebianChromium }, prefs, scanFailed, retry, "Chromium")
                                    }
                                }
                                Section.Electron -> {
                                    if (service.backendChoice == LinuxBackendChoice.UML) {
                                        Text(if (service.uml.nativeWayland) "Electron 示例以普通用户通过原生 Wayland 启动。"
                                            else "Electron 示例以普通用户通过 X11 启动。")
                                    } else {
                                        Text("兼容启动会关闭 Electron 沙箱，并在 Wayland 下使用软件渲染。",
                                            style = MaterialTheme.typography.bodyMedium)
                                        CompatibilityList(apps?.filter { it.electron != null }?.distinctLaunchers(), prefs,
                                            scanFailed, retry, "Electron 应用")
                                    }
                                }
                                Section.Linux -> {
                                    val ready = service.installation == Installation.Ready
                                    Text("默认环境", style = MaterialTheme.typography.titleMedium)
                                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                        LinuxBackendChoice.entries.forEach { backend ->
                                            FilterChip(
                                                selected = service.backendChoice == backend,
                                                onClick = {
                                                    if (service.backendChoice != backend &&
                                                        (service.tabs.any { !it.exited } || graphics.activeCount > 0)) {
                                                        confirmSwitch = backend
                                                    } else service.switchBackend(backend)
                                                },
                                                enabled = service.pendingBackend == null &&
                                                    (backend != LinuxBackendChoice.UML || umlSupported()),
                                                label = { Text(backend.label) },
                                            )
                                        }
                                    }
                                    service.pendingBackend?.let { target ->
                                        Text("正在关闭当前环境，结束后切换到 ${target.label}。")
                                        TextButton(onClick = service::cancelSwitch) { Text("取消后续切换") }
                                    }
                                    service.backendSwitchError?.let {
                                        Text(it, color = MaterialTheme.colorScheme.error)
                                    }
                                    Text(when (val state = service.installation) {
                                        Installation.Ready -> when (service.backendChoice) {
                                            LinuxBackendChoice.UML -> "UML Debian 已安装 · 独立 16 GiB 磁盘"
                                            else -> "Debian 已安装 · $DEBIAN_HOME"
                                        }
                                        Installation.Absent -> "请在首页安装 Debian"
                                        is Installation.Working -> state.message
                                        is Installation.Failed -> state.message
                                    })
                                    if (service.backendChoice == LinuxBackendChoice.UML) {
                                        Text("客体内存 · ${service.uml.memory.label}。关机后更改并重新启动生效。")
                                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                            UmlMemory.entries.forEach { memory ->
                                                FilterChip(
                                                    selected = service.uml.memory == memory,
                                                    onClick = { service.uml.setMemoryWhileStopped(memory) },
                                                    enabled = !service.uml.running(),
                                                    label = { Text(memory.label) },
                                                )
                                            }
                                        }
                                        Row(
                                            Modifier.fillMaxWidth().toggleable(
                                                value = service.uml.keepScreenOn,
                                                role = Role.Switch,
                                                onValueChange = service.uml::changeKeepScreenOn,
                                            ).padding(vertical = 8.dp),
                                            verticalAlignment = Alignment.CenterVertically,
                                        ) {
                                            Column(Modifier.weight(1f).padding(end = 16.dp)) {
                                                Text("UML 前台保持屏幕常亮", style = MaterialTheme.typography.titleMedium)
                                                Text("UML 运行时生效。切到其他应用或关机后恢复自动息屏。长时间常亮会增加耗电。",
                                                    style = MaterialTheme.typography.bodyMedium)
                                            }
                                            Switch(checked = service.uml.keepScreenOn, onCheckedChange = null)
                                        }
                                        if (service.uml.running()) {
                                            OutlinedButton(onClick = shutdownUml) { Text("正常关闭 UML") }
                                        }
                                        Text("UML 和 tawcroot 保留独立 Debian。当前 UML 磁盘固定为 16 GiB。")
                                    }
                                    if (service.backendChoice == LinuxBackendChoice.TAWCROOT && ready && !service.needsSudo) {
                                        Text("sudo 已安装")
                                    }
                                    if (service.backendChoice == LinuxBackendChoice.TAWCROOT && service.needsSudo) OutlinedButton(
                                        onClick = installSudo, enabled = !service.installingSudo,
                                    ) {
                                        Text(if (service.installingSudo) "正在安装 sudo" else "安装 sudo")
                                    }
                                    if (service.backendChoice == LinuxBackendChoice.TAWCROOT) {
                                        service.sudoInstallError?.let { Text(it, color = MaterialTheme.colorScheme.error) }
                                        Text("示例应用包含 Mousepad、xeyes 和中文字体，需要联网安装。")
                                        FilledTonalButton(onClick = installGraphics, enabled = ready && graphics.installStatus == null) {
                                            Text(if (graphics.installError == null) "安装示例应用" else "重试安装示例应用")
                                        }
                                        graphics.installStatus?.let { Text(it); LinearProgressIndicator(Modifier.fillMaxWidth()) }
                                        graphics.installError?.let { Text(it, color = MaterialTheme.colorScheme.error) }
                                    }
                                }
                                Section.About -> {
                                    Text("Mobile Terminal ${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE})")
                                    Text("Android ${Build.VERSION.RELEASE} · API ${Build.VERSION.SDK_INT}")
                                    Text("设备架构 · ${Build.SUPPORTED_ABIS.first()}")
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun GpuStatus(gpu: GraphicsAcceleration, path: GpuPath) {
    val result = gpu.result(path)
    val mode = when {
        !gpu.automatic -> "已强制使用软件渲染"
        !gpu.potentialAdreno -> "此设备使用软件渲染"
        gpu.running == path -> "正在检测"
        result == null -> "尚未检测"
        result.hardware -> result.detail
        else -> "软件渲染 · ${result.detail}"
    }
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Text(path.label, style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.primary)
        Text(mode, style = MaterialTheme.typography.bodyMedium)
    }
}

@Composable
private fun CompatibilityList(apps: List<LinuxApp>?, prefs: LaunchPreferences, scanFailed: Boolean,
    retry: () -> Unit, category: String) {
    when {
        scanFailed -> TextButton(onClick = retry) { Text("读取失败，点击重试") }
        apps == null -> LinearProgressIndicator(Modifier.fillMaxWidth())
        apps.isEmpty() -> Text("未检测到 $category")
        else -> apps.forEach { app ->
            val approved = prefs.approved(app)
            Text(app.displayName, style = MaterialTheme.typography.titleMedium)
            if (approved) {
                Text("已记住兼容启动选择", style = MaterialTheme.typography.bodyMedium)
                OutlinedButton(onClick = { prefs.rememberChoice(app, false) }) { Text("恢复启动询问") }
            } else Text("启动时询问，可在确认框中记住选择。", style = MaterialTheme.typography.bodyMedium)
        }
    }
}
