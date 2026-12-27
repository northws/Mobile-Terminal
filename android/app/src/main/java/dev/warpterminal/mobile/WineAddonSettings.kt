package dev.warpterminal.mobile

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.util.Locale

@Composable
internal fun WineAddonSettings(service: TerminalService, start: (Intent) -> Unit) {
    val sessions = service.wineSessions
    val id = sessions.selected
    val task = sessions.addonTask
    val ready = service.installation == Installation.Ready
    val active = sessions.running(id) || sessions.stopping(id) || sessions.installing(id) || sessions.pendingRunner(id)
    var pending by rememberSaveable { mutableStateOf<WineAddon?>(null) }
    var target by rememberSaveable { mutableIntStateOf(id) }
    var importing by rememberSaveable { mutableStateOf<WineAddon?>(null) }
    val installed by key(id) {
        produceState<Set<WineAddon>?>(null, ready, sessions.addonRevision) {
            value = if (ready) withContext(Dispatchers.IO) { service.wine.installedAddons(id) } else null
        }
    }
    fun request(entry: WineAddon, remove: Boolean, uri: Uri? = null) {
        start(Intent(TerminalService.WINE_ADDON).setData(uri)
            .putExtra(TerminalService.WINE_ID, target).putExtra(TerminalService.APP_ID, entry.verb)
            .putExtra(TerminalService.REMOVE_ADDON, remove))
    }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        importing?.let { if (uri != null) request(it, false, uri) }
        importing = null
    }
    @Composable fun hint(text: String, error: Boolean = false) {
        Text(text, Modifier.padding(horizontal = 16.dp, vertical = 6.dp), style = MaterialTheme.typography.bodyMedium,
            color = if (error) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurfaceVariant)
    }
    SectionTitle("默认安装 · 全部容器")
    OutlinedCard(Modifier.fillMaxWidth().padding(horizontal = 16.dp)) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("cjkfonts · Wine Mono 10.1.0 · Gecko 2.47.4", style = MaterialTheme.typography.titleMedium)
            Text("中日韩字体与字体别名、.NET 运行时和内嵌网页支持。所有容器共用一份，离线可用。",
                color = MaterialTheme.colorScheme.onSurfaceVariant, style = MaterialTheme.typography.bodyMedium)
            Text(if (ready) "已安装" else "安装 Wine 时自动添加", color = MaterialTheme.colorScheme.primary,
                style = MaterialTheme.typography.labelLarge)
        }
    }
    if (!ready) return
    WineOfficePlugin(sessions, start)
    SectionTitle("Winetricks · 可选扩展")
    Row(Modifier.horizontalScroll(rememberScrollState()).padding(horizontal = 16.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        for (number in 1..sessions.count) {
            FilterChip(id == number, { sessions.choose(number) }, { Text(sessions.containerName(number)) })
        }
    }
    hint(if (active) "请先保存文件，关闭所有窗口并结束容器 $id，再更改扩展。"
        else "仅影响容器 $id。字体随安装包提供，运行库可从 Winlator 下载或导入离线文件。")
    if (task != null && task.first != id) hint("正在为容器 ${task.first} 处理 ${task.second.title}")
    for (item in WineAddon.entries) {
        if (item == WineAddon.LIBERATION) SectionTitle("字体")
        if (item == WineAddon.VCRUN2005) SectionTitle("运行库与图形")
        if (item == WineAddon.DIRECTSOUND) SectionTitle("音频与视频")
        val present = installed?.contains(item) == true
        val working = task == (id to item)
        val size = item.asset?.let { String.format(Locale.ROOT, "%.1f MiB", it.bytes / 1048576.0) } ?: "内置"
        ListItem(headlineContent = { Text(item.title) }, supportingContent = {
            Text("${item.description}\n${item.verb} · " + if (present) "已安装" else size)
        }, trailingContent = {
            TextButton(enabled = !active && task == null && installed != null, onClick = { target = id; pending = item }) {
                Text(when {
                    working && sessions.addonProgress in 1..99 -> "${sessions.addonProgress}%"
                    working -> "处理中"
                    present -> "移除"
                    else -> "安装"
                })
            }
        })
        if (working) LinearProgressIndicator(Modifier.fillMaxWidth().padding(horizontal = 16.dp))
        sessions.addonError?.takeIf { it.first == (id to item) }?.let { hint(it.second, true) }
    }
    pending?.takeIf { target == id }?.let { entry ->
        val remove = installed?.contains(entry) == true
        val download = !remove && entry.asset != null
        AlertDialog(onDismissRequest = { pending = null }, title = { Text(entry.title) }, text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(when {
                    remove -> "从容器 $target 移除此扩展并恢复原文件。依赖它的应用可能无法运行。"
                    download -> "为容器 $target 安装 Winlator 组件。请确认你有权使用相关运行库。离线安装可选择 wine-addons.zip 或 ${entry.asset?.name}。"
                    else -> "将内置字体安装到容器 $target 的 Windows 字体目录。"
                })
                if (download) OutlinedButton(onClick = {
                    importing = entry
                    pending = null
                    picker.launch(arrayOf("*/*"))
                }) { Text("导入离线文件") }
            }
        }, confirmButton = {
            Button(enabled = !active && task == null && installed != null, onClick = {
                pending = null
                request(entry, remove)
            }) { Text(if (remove) "移除" else if (download) "下载并安装" else "安装") }
        }, dismissButton = { TextButton(onClick = { pending = null }) { Text("取消") } })
    }
}
