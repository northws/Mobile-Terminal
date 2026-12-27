package dev.warpterminal.mobile

import android.content.Intent
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import java.text.DateFormat
import java.util.Date
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

@Composable
internal fun WineOfficePlugin(sessions: WineSessions, start: (Intent) -> Unit) {
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) start(Intent(TerminalService.WINE_OFFICE).setData(uri))
    }
    val progress = sessions.officeProgress
    SectionTitle("运行时插件")
    OutlinedCard(Modifier.fillMaxWidth().padding(horizontal = 16.dp)) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("Wine4Office ${WineOffice.VERSION} · 实验性", style = MaterialTheme.typography.titleMedium)
            Text("专用 Wine 11.14 容器，默认使用 XWayland。插件不含 Microsoft Office，请自备安装程序和许可。建议预留 5 GiB，再为 Office 留出空间。",
                style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            when {
                progress >= 100 -> {
                    Text(if (progress == 101) "正在创建 Office 容器" else "正在解包并验证 Wine4Office")
                    LinearProgressIndicator(Modifier.fillMaxWidth())
                }
                progress >= 0 -> {
                    Text("正在获取并校验插件 · $progress%")
                    LinearProgressIndicator(progress = { progress / 100f }, Modifier.fillMaxWidth())
                }
                sessions.officeReady -> {
                    Text("已安装", color = MaterialTheme.colorScheme.primary, style = MaterialTheme.typography.labelLarge)
                    FilledTonalButton(onClick = { start(Intent(TerminalService.WINE_OFFICE)
                        .putExtra(TerminalService.CREATE_OFFICE, true)) }) { Text("新建 Office 容器") }
                }
                else -> {
                    FilledTonalButton(onClick = { start(Intent(TerminalService.WINE_OFFICE)) }) { Text("下载并安装 · 388 MiB") }
                    TextButton(onClick = { picker.launch(arrayOf("*/*")) }) { Text("导入官方 .tar.zst 文件") }
                }
            }
            sessions.officeStatus?.let { Text(it, style = MaterialTheme.typography.bodyMedium) }
        }
    }
}

@Composable
internal fun WineSnapshotDialog(service: TerminalService, id: Int, start: (Intent) -> Unit, dismiss: () -> Unit) {
    val sessions = service.wineSessions
    val task = sessions.snapshotTask
    val active = sessions.running(id) || sessions.stopping(id) || sessions.installing(id)
    val editable = !active && !sessions.pendingRunner(id) && task == null
    var title by rememberSaveable(id) { mutableStateOf("") }
    var pending by rememberSaveable(id) { mutableStateOf<String?>(null) }
    var action by rememberSaveable(id) { mutableStateOf(SnapshotAction.RESTORE) }
    var error by remember(id) { mutableStateOf(false) }
    val entries by produceState<List<WineSnapshot>?>(null, id, sessions.snapshotRevision) {
        try {
            value = withContext(Dispatchers.IO) { service.wine.snapshots.list(id) }
            error = false
        } catch (e: kotlinx.coroutines.CancellationException) { throw e }
        catch (_: Exception) { error = true }
    }
    fun send(operation: SnapshotAction, value: String) {
        start(Intent(TerminalService.WINE_SNAPSHOT).putExtra(TerminalService.WINE_ID, id)
            .putExtra(TerminalService.APP_ID, operation.name).putExtra(TerminalService.APP_NAME, value))
    }
    AlertDialog(onDismissRequest = dismiss, title = { Text("${sessions.containerName(id)} · 快照") }, text = {
        Column(Modifier.fillMaxWidth().verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("保存 C 盘、注册表、依赖项、快捷方式和容器设置。共享 D 盘与临时文件不在快照内。每份快照占用一份容器空间。")
            if (task != null) {
                Text("正在为容器 ${task.first} ${task.second.label}快照")
                LinearProgressIndicator(Modifier.fillMaxWidth())
            } else if (sessions.pendingRunner(id)) Text("请先准备容器的 Wine 运行时。")
            else if (active) Text("请先保存文件并关闭容器，再管理快照。", color = MaterialTheme.colorScheme.primary)
            sessions.snapshotResult?.takeIf { it.first == id }?.let { Text(it.second, color = MaterialTheme.colorScheme.primary) }
            OutlinedTextField(value = title, onValueChange = { title = it.take(64) }, label = { Text("快照名称") },
                enabled = editable, singleLine = true, modifier = Modifier.fillMaxWidth())
            FilledTonalButton(enabled = editable && title.isNotBlank(), onClick = {
                send(SnapshotAction.CREATE, title.trim())
                title = ""
            }) { Text("创建快照") }
            HorizontalDivider()
            when {
                error -> Text("读取快照失败，请检查存储空间。")
                entries == null -> LinearProgressIndicator(Modifier.fillMaxWidth())
                entries.isNullOrEmpty() -> Text("暂无快照")
            }
            for (entry in entries.orEmpty()) {
                Text(entry.name, style = MaterialTheme.typography.titleSmall)
                Text("${DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT).format(Date(entry.created))} · ${entry.bytes / 1048576} MiB",
                    style = MaterialTheme.typography.bodySmall)
                Row {
                    for (item in listOf(SnapshotAction.RESTORE, SnapshotAction.DELETE)) {
                        TextButton(enabled = editable, onClick = { pending = entry.key; action = item }) { Text(item.label) }
                    }
                }
                HorizontalDivider()
            }
        }
    }, confirmButton = { TextButton(onClick = dismiss) { Text("完成") } })
    entries?.firstOrNull { it.key == pending }?.let { entry ->
        AlertDialog(onDismissRequest = { pending = null }, title = { Text("${action.label}「${entry.name}」？") },
            text = { Text(if (action == SnapshotAction.RESTORE) "将先自动备份当前容器，再恢复到此快照。请确保有两份容器的可用空间。"
                else "删除后无法恢复这份快照。当前容器不会改变。") },
            confirmButton = { Button(enabled = editable, onClick = { pending = null; send(action, entry.key) }) { Text(action.label) } },
            dismissButton = { TextButton(onClick = { pending = null }) { Text("取消") } })
    }
}
