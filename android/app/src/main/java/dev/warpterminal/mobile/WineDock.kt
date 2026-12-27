package dev.warpterminal.mobile

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.foundation.clickable
import androidx.compose.runtime.key
import androidx.compose.runtime.produceState
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material.icons.filled.Check
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.foundation.selection.toggleable
import androidx.compose.ui.semantics.Role
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp

@Composable
internal fun WineInstall(error: String?, start: (Intent) -> Unit) {
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) start(Intent(TerminalService.INSTALL).setData(uri))
    }
    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.TopCenter) {
        Column(Modifier.widthIn(max = 600.dp).fillMaxWidth().verticalScroll(rememberScrollState()).padding(24.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp)) {
            Text("安装 Wine", style = MaterialTheme.typography.headlineMedium)
            Text("通过 Winlator 运行 Windows 应用，无需安装 Debian。基础包约 78 MiB，默认 Wine 11.23 另需下载约 94 MiB，建议为首个容器预留 4 GiB。自动安装 cjkfonts、Wine Mono 和 Gecko。")
            error?.let { Text(it, color = MaterialTheme.colorScheme.error) }
            Button(onClick = { start(Intent(TerminalService.INSTALL)) }) { Text("下载并安装") }
            OutlinedButton(onClick = { picker.launch(arrayOf("*/*")) }) { Text("导入离线包 ZIP") }
        }
    }
}

@Composable
internal fun WineDock(service: TerminalService, start: (Intent) -> Unit, modifier: Modifier, addons: () -> Unit) {
    val wine = service.wineSessions
    val id = wine.selected
    val config = wine.profile(id)
    val office = wine.isOffice(id)
    val runner = wine.runner(id)
    val pending = wine.pendingRunner(id)
    val unlocked = !wine.stopping(id) && !wine.installing(id)
    val enabled = unlocked && !pending
    var snapshots by rememberSaveable(id) { mutableStateOf(false) }
    if (snapshots) WineSnapshotDialog(service, id, start) { snapshots = false }
    val programs by key(id) {
        produceState(emptyList<String>(), office, wine.running(id), wine.deploying == id, wine.snapshotRevision) {
            value = if (office) withContext(Dispatchers.IO) { service.wine.officePrograms(id).keys.toList() } else emptyList()
        }
    }
    var showConfig by rememberSaveable(id) { mutableStateOf(pending) }
    val gpuPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) start(Intent(TerminalService.WINE_GPU).setData(uri))
    }
    var importing by rememberSaveable { mutableIntStateOf(1) }
    fun launch(name: String? = null, uri: Uri? = null) {
        start(Intent(TerminalService.WINE_APP).setData(uri)
            .putExtra(TerminalService.WINE_ID, if (uri != null) importing else wine.selected)
            .putExtra(TerminalService.APP_FILE, name))
    }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) launch(uri = uri)
    }
    Box(modifier.fillMaxWidth(), contentAlignment = Alignment.TopCenter) {
        Column(Modifier.widthIn(max = 800.dp).fillMaxWidth().verticalScroll(rememberScrollState()).padding(20.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Text("Windows 应用", style = MaterialTheme.typography.headlineMedium)
            Text("${runner.label}  ·  Box64 0.4.4" + if (pending) "  ·  待准备" else "", color = MaterialTheme.colorScheme.onSurfaceVariant)
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                for (id in 1..wine.count) FilterChip(wine.selected == id, { wine.choose(id) }, { Text(wine.containerName(id)) })
                TextButton(enabled = wine.officeProgress < 0, onClick = { wine.choose(wine.count + 1) }) { Text("新建容器") }
            }
            if (wine.running(wine.selected)) {
                val windows = service.graphics.tabs.count { it.wineContainer == wine.selected && it.error == null }
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    Text("运行中 · $windows 个窗口", Modifier.weight(1f))
                    TextButton(onClick = { wine.shutdown(wine.selected) }, enabled = !wine.stopping(wine.selected) && wine.deploying != id) {
                        Text("关闭容器")
                    }
                }
            }
            wine.message?.let { Text(it, color = MaterialTheme.colorScheme.primary) }
            wine.runnerResult?.takeIf { it.first == id }?.let { Text(it.second, style = MaterialTheme.typography.bodyMedium) }
            if (office && runner == WineRunner.OFFICE) key(id) {
                OfficeInstaller(service, id, programs.isEmpty(), enabled && !wine.running(id), start)
            }
            OutlinedCard(Modifier.fillMaxWidth()) {
                Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text(wine.containerName(id), style = MaterialTheme.typography.titleMedium)
                            Text("${config.display.label} · ${config.scale.label} · ${config.renderer.label}",
                                style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                        TextButton(onClick = { showConfig = !showConfig }, enabled = !pending) { Text(if (showConfig) "收起设置" else "容器设置") }
                    }
                    if (showConfig || pending || wine.runnerTask?.first == id) {
                        WineRunnerSettings(service, id, unlocked && !wine.running(id), start)
                    }
                    if (showConfig && !pending) {
                        val editable = enabled && !wine.running(id)
                        fun save(value: WineProfile) = wine.save(wine.selected, value)
                        HorizontalDivider()
                        if (!editable) WineHint("关闭所有窗口并结束容器后可修改设置。运行时可从悬浮菜单调整当前窗口的缩放。")
                        WineGroup("窗口与显示")
                        val wayland = service.wine.runners.wayland(runner)
                        WineChoice("显示后端", config.display, WineDisplay.entries, editable, { it.label },
                            { it == WineDisplay.X11 || wayland }) {
                            save(config.copy(display = it, gl = if (it == WineDisplay.WAYLAND) WineGl.DEFAULT else config.gl))
                        }
                        WineChoice("窗口缩放", config.scale, WineScale.entries, editable, { it.label }) {
                            save(config.copy(scale = it))
                        }
                        WineHint("窗口随 Android 可用空间调整。比例越小，能显示的内容越多。100% 按屏幕像素显示。")
                        HorizontalDivider()
                        WineGroup("图形")
                        WineDriverSettings(service, config, editable, start, ::save)
                        WineChoice("Direct3D 渲染", config.renderer, WineRenderer.entries, editable,
                            { it.label }, { it == WineRenderer.BUILTIN || wine.gpuReady }) {
                            save(config.copy(renderer = it))
                        }
                        if (office) WineHint("Office 离线安装固定使用 Wine4Office、XWayland、软件渲染和 Box64 默认预设。")
                        Text("DXVK 2.4.1 用于 Direct3D 8–11，VKD3D 2.14.1 增加 Direct3D 12 支持。DXVK 和 Zink 自动启用 Turnip，需要兼容的 Adreno GPU。",
                            style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        if (!wine.gpuReady && wine.gpuProgress == null) {
                            OutlinedButton(onClick = { start(Intent(TerminalService.WINE_GPU)) }) { Text("下载 GPU 组件 · 6.4 MiB") }
                            TextButton(onClick = { gpuPicker.launch(arrayOf("*/*")) }) { Text("导入 GPU 离线包 ZIP") }
                        }
                        if (config.gpu) {
                            WineChoice("DXVK 帧率上限", config.frameLimit, WineFrameLimit.entries, editable, { it.label }) {
                                save(config.copy(frameLimit = it))
                            }
                            WineChoice("报告显存上限", config.memory, WineMemory.entries, editable, { it.label }) {
                                save(config.copy(memory = it))
                            }
                            WineChoice("DXVK 性能叠层", config.hud, WineHud.entries, editable, { it.label }) {
                                save(config.copy(hud = it))
                            }
                            WineHint("这些选项用于 DXVK。显存上限只影响应用读到的数值，不会预留设备内存。")
                        }
                        HorizontalDivider()
                        WineGroup("运行与输入")
                        WineChoice("Box64 预设", config.preset, WineBoxPreset.entries, editable, { it.label }) {
                            save(config.copy(preset = it))
                        }
                        WineHint("性能预设可能导致部分应用异常。遇到闪退时可切回默认或尝试稳定预设。")
                        WineToggle("播放 Windows 音频", config.sound, editable) { save(config.copy(sound = it)) }
                        WineToggle("外接手柄 · XInput", config.gamepad, editable) { save(config.copy(gamepad = it)) }
                        if (config.display == WineDisplay.X11) {
                            WineToggle("中文输入 · Unicode 转发", config.chinese, editable) { save(config.copy(chinese = it)) }
                        } else WineHint("中文输入由 Wayland 输入法协议处理。")
                        TextButton(onClick = { save(WineProfile()) }, enabled = editable && config != WineProfile()) {
                            Text("恢复此容器的默认设置")
                        }
                    }
                }
            }
            if (pending) return@Column
            Text("选项", style = MaterialTheme.typography.titleMedium)
            OutlinedCard(Modifier.fillMaxWidth()) {
                WineOption("winecfg", "配置 Windows 版本、函数库和驱动器", enabled) { launch(WineSessions.WINECFG) }
                WineOption("依赖项", "Winetricks 扩展与 Wine4Office 插件", true, action = addons)
                WineOption("快照", "创建、恢复和管理容器状态", true) { snapshots = true }
                WineOption("任务管理器", "查看并管理当前容器的进程", enabled, last = true) { launch(WineSessions.TASK_MANAGER) }
            }
            wine.gpuProgress?.let {
                Text(if (it == 100) "正在解包 GPU 组件" else "正在获取并校验 GPU 组件 · $it%")
                LinearProgressIndicator(progress = { it / 100f }, modifier = Modifier.fillMaxWidth())
            }
            Button(enabled = enabled, onClick = { importing = wine.selected; picker.launch(arrayOf("*/*")) }) {
                Text("导入并运行 EXE 或 MSI")
            }
            HorizontalDivider()
            Text("应用", style = MaterialTheme.typography.titleMedium)
            for (program in programs) {
                OutlinedCard(onClick = { launch(WineSessions.OFFICE_LINK + program) }, enabled = enabled,
                    modifier = Modifier.fillMaxWidth()) { Text(program, Modifier.padding(16.dp), style = MaterialTheme.typography.titleMedium) }
            }
            for (name in listOf(null, WineSessions.SEVEN_ZIP, WineSessions.EXPLORER) + wine.shortcuts) {
                OutlinedCard(onClick = { launch(name) }, enabled = enabled, modifier = Modifier.fillMaxWidth()) {
                    Text(name ?: "记事本", Modifier.padding(16.dp), style = MaterialTheme.typography.titleMedium)
                }
            }
            Text("从顶部“文件”菜单导入的文件位于 D 盘的 Downloads 文件夹。各容器共用 D 盘，请只运行可信程序。",
                style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

@Composable
private fun WineOption(title: String, subtitle: String, enabled: Boolean, last: Boolean = false, action: () -> Unit) {
    ListItem(headlineContent = { Text(title) }, supportingContent = { Text(subtitle) },
        trailingContent = { Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, null) },
        modifier = Modifier.fillMaxWidth().clickable(enabled = enabled, role = Role.Button, onClick = action),
        colors = ListItemDefaults.colors(containerColor = MaterialTheme.colorScheme.surface,
            headlineColor = if (enabled) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.outline))
    if (!last) HorizontalDivider(Modifier.padding(start = 16.dp))
}

@Composable
private fun WineGroup(title: String) {
    Text(title, style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.primary)
}

@Composable
internal fun WineHint(text: String) {
    Text(text, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
}

@Composable
internal fun <T> WineChoice(title: String, value: T, options: List<T>, enabled: Boolean,
    label: (T) -> String, available: (T) -> Boolean = { true }, select: (T) -> Unit) {
    var open by remember { mutableStateOf(false) }
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(title, Modifier.weight(1f))
        Box {
            TextButton(onClick = { open = true }, enabled = enabled) {
                Text(label(value))
                Icon(Icons.Default.ArrowDropDown, contentDescription = title)
            }
            DropdownMenu(expanded = open && enabled, onDismissRequest = { open = false }) {
                for (item in options) DropdownMenuItem(
                    text = { Text(label(item)) }, enabled = available(item),
                    trailingIcon = { if (value == item) Icon(Icons.Default.Check, contentDescription = "已选择") },
                    onClick = { open = false; select(item) },
                )
            }
        }
    }
}

@Composable
internal fun WineToggle(label: String, checked: Boolean, enabled: Boolean, change: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).toggleable(checked, enabled, Role.Switch, change),
        verticalAlignment = Alignment.CenterVertically) {
        Text(label, Modifier.weight(1f))
        Switch(checked, onCheckedChange = null, enabled = enabled)
    }
}
