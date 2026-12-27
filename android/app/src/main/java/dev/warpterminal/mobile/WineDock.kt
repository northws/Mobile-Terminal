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
            Text("Wine 10.10  ·  Box64 0.4.4  ·  XWayland", color = MaterialTheme.colorScheme.onSurfaceVariant)
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                for (id in 1..wine.count) FilterChip(wine.selected == id, { wine.choose(id) }, { Text("容器 $id") })
                TextButton(onClick = { wine.choose(wine.count + 1) }) { Text("新建容器") }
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
