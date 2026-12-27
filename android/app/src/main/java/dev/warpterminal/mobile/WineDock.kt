package dev.warpterminal.mobile

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.foundation.selection.toggleable
import androidx.compose.ui.semantics.Role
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
            Text("通过 Winlator 运行 Windows 应用，无需安装 Debian。下载约 78 MiB，建议为首个容器预留 1.5 GiB。")
            error?.let { Text(it, color = MaterialTheme.colorScheme.error) }
            Button(onClick = { start(Intent(TerminalService.INSTALL)) }) { Text("下载并安装") }
            OutlinedButton(onClick = { picker.launch(arrayOf("*/*")) }) { Text("导入离线包 ZIP") }
        }
    }
}

@Composable
internal fun WineDock(service: TerminalService, start: (Intent) -> Unit, modifier: Modifier) {
    val wine = service.wineSessions
    val config = wine.profile(wine.selected)
    var showConfig by rememberSaveable { mutableStateOf(false) }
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
            Text("Wine 10.10  ·  Box64 0.4.4", color = MaterialTheme.colorScheme.onSurfaceVariant)
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                for (id in 1..wine.count) FilterChip(wine.selected == id, { wine.choose(id) }, { Text("容器 $id") })
                TextButton(onClick = { wine.choose(wine.count + 1) }) { Text("新建容器") }
            }
            OutlinedCard(Modifier.fillMaxWidth()) {
                Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text("容器 ${wine.selected}", style = MaterialTheme.typography.titleMedium)
                            Text("${config.display.label} · ${config.renderer.label}", style = MaterialTheme.typography.bodyMedium)
                        }
                        TextButton(onClick = { showConfig = !showConfig }) { Text(if (showConfig) "收起设置" else "容器设置") }
                    }
                    if (showConfig) {
                        val editable = !wine.running(wine.selected) && !wine.stopping(wine.selected)
                        fun save(value: WineProfile) = wine.save(wine.selected, value)
                        HorizontalDivider()
                        if (!editable) Text("请先关闭窗口并结束容器，再修改设置。")
                        Text("显示后端", style = MaterialTheme.typography.labelLarge)
                        Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            for (display in WineDisplay.entries) FilterChip(config.display == display,
                                { save(config.copy(display = display)) }, { Text(display.label) }, enabled = editable)
                        }
                        Text("Direct3D 渲染", style = MaterialTheme.typography.labelLarge)
                        Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            for (renderer in WineRenderer.entries) FilterChip(config.renderer == renderer,
                                { save(config.copy(renderer = renderer)) }, { Text(renderer.label) },
                                enabled = editable && (renderer == WineRenderer.BUILTIN || wine.gpuReady))
                        }
                        Text("DXVK 2.4.1 用于 Direct3D 8–11，VKD3D 2.14.1 增加 Direct3D 12 支持。Turnip 26.3.2 需要兼容的 Adreno GPU。",
                            style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        if (!wine.gpuReady && wine.gpuProgress == null) {
                            OutlinedButton(onClick = { start(Intent(TerminalService.WINE_GPU)) }) { Text("下载 GPU 组件 · 6.4 MiB") }
                            TextButton(onClick = { gpuPicker.launch(arrayOf("*/*")) }) { Text("导入 GPU 离线包 ZIP") }
                        }
                        WineToggle("播放 Windows 音频", config.sound, editable) { save(config.copy(sound = it)) }
                        WineToggle("外接手柄 · XInput", config.gamepad, editable) { save(config.copy(gamepad = it)) }
                        if (config.display == WineDisplay.X11) {
                            WineToggle("中文输入 · Unicode 转发", config.chinese, editable) { save(config.copy(chinese = it)) }
                        } else Text("中文输入由 Wayland 输入法协议处理。", style = MaterialTheme.typography.bodySmall)
                    }
                }
            }
            wine.gpuProgress?.let {
                Text(if (it == 100) "正在解包 GPU 组件" else "正在获取并校验 GPU 组件 · $it%")
                LinearProgressIndicator(progress = { it / 100f }, modifier = Modifier.fillMaxWidth())
            }
            if (wine.running(wine.selected)) {
                val windows = service.graphics.tabs.count { it.wineContainer == wine.selected && it.error == null }
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    Text("运行中 · $windows 个窗口", Modifier.weight(1f))
                    TextButton(onClick = { wine.shutdown(wine.selected) }, enabled = !wine.stopping(wine.selected)) {
                        Text("关闭容器")
                    }
                }
            }
            Button(enabled = !wine.stopping(wine.selected), onClick = { importing = wine.selected; picker.launch(arrayOf("*/*")) }) {
                Text("导入并运行 EXE 或 MSI")
            }
            wine.message?.let { Text(it, color = MaterialTheme.colorScheme.primary) }
            HorizontalDivider()
            Text("应用", style = MaterialTheme.typography.titleMedium)
            for (name in listOf(null, WineSessions.SEVEN_ZIP, WineSessions.EXPLORER) + wine.shortcuts) {
                OutlinedCard(onClick = { launch(name) }, enabled = !wine.stopping(wine.selected), modifier = Modifier.fillMaxWidth()) {
                    Text(name ?: "记事本", Modifier.padding(16.dp), style = MaterialTheme.typography.titleMedium)
                }
            }
            Text("从顶部“文件”菜单导入的文件位于 D 盘的 Downloads 文件夹。各容器共用 D 盘，请只运行可信程序。",
                style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

@Composable
private fun WineToggle(label: String, checked: Boolean, enabled: Boolean, change: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).toggleable(checked, enabled, Role.Switch, change),
        verticalAlignment = Alignment.CenterVertically) {
        Text(label, Modifier.weight(1f))
        Switch(checked, onCheckedChange = null, enabled = enabled)
    }
}
