package dev.warpterminal.mobile

import android.content.Intent
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

@Composable
internal fun OfficeInstaller(service: TerminalService, id: Int, empty: Boolean, idle: Boolean, start: (Intent) -> Unit) {
    val sessions = service.wineSessions
    val busy = sessions.deploying == id
    val status = sessions.deploymentStatus?.takeIf { it.first == id }?.second
    if (!empty && !busy) {
        val editions by produceState(emptyList<OfficeEdition>(), id, sessions.snapshotRevision, idle) {
            value = withContext(Dispatchers.IO) { service.wine.officeEditions(id) }
        }
        if (editions.isEmpty() && status == null) return
        OutlinedCard(Modifier.fillMaxWidth()) {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                if (editions.isNotEmpty()) Text(editions.joinToString("、") { it.label }, style = MaterialTheme.typography.titleMedium)
                if (status != null) Text(status, style = MaterialTheme.typography.bodyMedium)
                if (editions.any { it.ltsc2024 }) {
                    Text("如果 Excel 或 PowerPoint 提示修复，请核对批量许可。持有 Microsoft 365 企业应用版许可时，可新建容器并导入 Current 离线源。此容器和 D 盘文件会保留。", style = MaterialTheme.typography.bodySmall)
                    if (idle) NewOfficeContainer(sessions, start)
                }
            }
        }
        return
    }
    var open by rememberSaveable { mutableStateOf(false) }
    var refresh by remember { mutableIntStateOf(0) }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) start(Intent(TerminalService.IMPORT_OFFICE).setData(uri)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION).putExtra(TerminalService.WINE_ID, id))
    }
    val source by produceState<Pair<Boolean, List<OfficeMedia>>?>(null, id, idle, refresh, sessions.snapshotRevision, sessions.mediaRevision) {
        value = if (idle) withContext(Dispatchers.IO) {
            service.wine.hasOfficeClient(id) to OfficeMedia.find(service.wine.home)
        } else null
    }
    val existing = source?.first == true
    val media = source?.second.orEmpty()
    OutlinedCard(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("Microsoft Office", style = MaterialTheme.typography.titleMedium)
            if (status != null) Text(status, style = MaterialTheme.typography.bodyMedium)
            when {
                busy -> {
                    LinearProgressIndicator(Modifier.fillMaxWidth())
                    Text(if (sessions.importingOffice) "正在解压并检查离线源，原文件会保留。" else "安装窗口可能暂时关闭。请保持容器运行，等待安装结果。", style = MaterialTheme.typography.bodySmall)
                }
                !idle -> Text("请先关闭此容器再安装 Office。")
                source == null -> LinearProgressIndicator(Modifier.fillMaxWidth())
                existing -> {
                    Text("检测到已有的 Click-to-Run 服务。请在新容器中使用离线源，原容器和 D 盘文件会保留。")
                    NewOfficeContainer(sessions, start)
                }
                media.isEmpty() -> {
                    Text("可从安卓下载目录选择 Office.zip，或将 setup.exe 和 Office/Data 解压到 D:\\Downloads。支持 64 位简体中文和英语。")
                    TextButton(onClick = { refresh++ }) { Text("重新检测") }
                }
                else -> {
                    Text("已找到 64 位离线源 · ${media.first().version}", style = MaterialTheme.typography.bodyMedium)
                    Text("此处的 Microsoft 365 选项使用 Current 通道，LTSC 使用对应年份的批量许可通道。请按许可选择。", style = MaterialTheme.typography.bodySmall)
                    FilledTonalButton(enabled = sessions.deploying == null, onClick = { open = true }) { Text("安装离线 Office") }
                }
            }
            if (idle && empty && source != null && !existing) {
                OutlinedButton(enabled = sessions.deploying == null, onClick = { picker.launch(arrayOf("*/*")) }) {
                    Text("从安卓导入 Office ZIP")
                }
                Text("仅选择可信离线包。导入需要解压空间，安装另需至少 8 GiB。", style = MaterialTheme.typography.bodySmall)
            }
        }
    }
    if (!open || !idle || existing || media.isEmpty()) return
    var index by rememberSaveable(sessions.mediaRevision) { mutableIntStateOf(0) }
    val item = media.getOrElse(index) { media.first() }
    var language by rememberSaveable(item.sourcePath, item.version, item.languages) { mutableStateOf(item.languages.first()) }
    var edition by rememberSaveable(item.sourcePath, item.version) { mutableStateOf<OfficeEdition?>(null) }
    AlertDialog(onDismissRequest = { open = false }, title = { Text("安装离线 Office") }, text = {
        Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("Office 容器 $id · 64 位")
            Text(item.setupPath, style = MaterialTheme.typography.bodySmall)
            if (media.size > 1) WineChoice("版本", item, media, true,
                { it.version + " · " + it.sourcePath }) { index = media.indexOf(it) }
            else Text("版本 ${item.version}")
            WineChoice("语言", language, item.languages, true, { if (it == "zh-cn") "简体中文" else "英语" }) { language = it }
            Text("选择与离线源和许可匹配的产品。安装需至少 8 GiB 可用空间。", style = MaterialTheme.typography.bodyMedium)
            if (edition?.ltsc2024 == true) {
                Text("LTSC 2024 的批量许可兼容性尚未确认。专业增强版的 Excel 和 PowerPoint 实测仍提示修复。", color = MaterialTheme.colorScheme.error)
            }
            for (option in OfficeEdition.entries) {
                Row(Modifier.fillMaxWidth().selectable(edition == option, role = Role.RadioButton) { edition = option }
                    .heightIn(min = 48.dp), verticalAlignment = Alignment.CenterVertically) {
                    RadioButton(edition == option, onClick = null)
                    Spacer(Modifier.width(12.dp))
                    Text(option.label)
                }
            }
        }
    }, confirmButton = {
        Button(enabled = edition != null && sessions.deploying == null, onClick = {
            open = false
            start(Intent(TerminalService.DEPLOY_OFFICE).putExtra(TerminalService.WINE_ID, id)
                .putExtra(TerminalService.APP_FILE, item.setupPath).putExtra(TerminalService.OFFICE_SOURCE, item.sourcePath)
                .putExtra(TerminalService.OFFICE_VERSION, item.version).putExtra(TerminalService.OFFICE_LANGUAGE, language)
                .putExtra(TerminalService.APP_ID, edition?.product))
        }) { Text("开始安装") }
    }, dismissButton = { TextButton(onClick = { open = false }) { Text("取消") } })
}

@Composable
private fun NewOfficeContainer(sessions: WineSessions, start: (Intent) -> Unit) {
    FilledTonalButton(enabled = sessions.canCreate && sessions.officeReady && sessions.deploying == null,
        onClick = { start(Intent(TerminalService.WINE_OFFICE).putExtra(TerminalService.CREATE_OFFICE, true)) }) {
        Text("新建 Office 容器")
    }
    if (sessions.officeProgress == 101) LinearProgressIndicator(Modifier.fillMaxWidth())
    sessions.officeStatus?.let { Text(it) }
}
