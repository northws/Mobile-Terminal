package dev.warpterminal.mobile

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp

@Composable
internal fun WineRunnerSettings(service: TerminalService, id: Int, editable: Boolean, start: (Intent) -> Unit) {
    val sessions = service.wineSessions
    val current = sessions.runner(id)
    val pending = sessions.pendingRunner(id)
    val task = sessions.runnerTask
    val options = WineRunner.entries.filter { it != WineRunner.OFFICE || sessions.isOffice(id) }
    var choice by rememberSaveable(id, current) { mutableStateOf(current) }
    var confirm by rememberSaveable(id, current) { mutableStateOf(false) }
    var importing by rememberSaveable { mutableStateOf<WineRunner?>(null) }
    var target by rememberSaveable { mutableIntStateOf(id) }
    fun request(number: Int, version: WineRunner, uri: Uri? = null) {
        start(Intent(TerminalService.WINE_RUNNER).setData(uri).putExtra(TerminalService.WINE_ID, number)
            .putExtra(TerminalService.APP_ID, version.name))
    }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        importing?.let { if (uri != null) request(target, it, uri) }
        importing = null
    }
    val ready = remember(choice, task, sessions.officeReady) { service.wine.runners.installed(choice) }
    WineChoice("运行时版本", choice, options, editable && task == null,
        { it.label + if (it == current && !pending) " · 当前" else "" }) { choice = it }
    if (task?.first == id) {
        val progress = sessions.runnerProgress
        val phase = when {
            progress == 101 -> "正在准备容器和系统文件"
            progress >= 100 -> "正在解压并验证加载器"
            else -> "正在获取并校验 · $progress%"
        }
        Text("${task.second.label} · $phase", style = MaterialTheme.typography.bodyMedium)
        if (progress in 0..99) LinearProgressIndicator(progress = { progress / 100f }, modifier = Modifier.fillMaxWidth())
        else LinearProgressIndicator(Modifier.fillMaxWidth())
    } else if (pending || current != choice || !ready) {
        if (pending) Text("新容器默认使用 Wine 11.23。也可选择内置的 Winlator Wine 10.10。", style = MaterialTheme.typography.bodySmall)
        if (choice.proton) Text("使用 Proton 的 Wine 运行时。Steam 客户端、启动脚本和反作弊服务不在此容器内。",
            style = MaterialTheme.typography.bodySmall)
        val asset = choice.asset
        if (asset != null && !ready) Text(asset.name, style = MaterialTheme.typography.bodySmall)
        if (!pending) Text("切换前会自动创建快照，需预留约两份容器空间。可通过快照恢复原版本。", style = MaterialTheme.typography.bodySmall)
        if (!ready && asset == null) Text("请从依赖项安装 ${choice.label}。")
        else {
            FilledTonalButton(enabled = editable && task == null, onClick = {
                if (pending) request(id, choice) else confirm = true
            }) {
                Text(if (!ready) "下载并启用 · ${(asset!!.bytes + 1048575) / 1048576} MiB" else "启用 ${choice.label}")
            }
            if (!ready) TextButton(enabled = editable && task == null, onClick = {
                target = id
                importing = choice
                picker.launch(arrayOf("*/*"))
            }) { Text("导入离线归档并启用") }
        }
    }
    if (confirm) AlertDialog(onDismissRequest = { confirm = false }, title = { Text("切换运行时") }, text = {
        Text("将${sessions.containerName(id)}从 ${current.label} 切换到 ${choice.label}。应用会先创建快照。新版本可能影响已安装的应用。")
    }, confirmButton = {
        Button(enabled = editable && task == null, onClick = { confirm = false; request(id, choice) }) { Text("备份并切换") }
    }, dismissButton = { TextButton(onClick = { confirm = false }) { Text("取消") } })
}
