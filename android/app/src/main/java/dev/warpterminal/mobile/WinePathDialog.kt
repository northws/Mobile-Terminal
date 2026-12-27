package dev.warpterminal.mobile

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

@Composable
internal fun WinePathDialog(service: TerminalService, id: Int, dismiss: () -> Unit) {
    val files = remember(service, id) { service.wine.files(id) }
    var folder by rememberSaveable(id) { mutableStateOf("C:\\") }
    var path by rememberSaveable(id) { mutableStateOf(folder) }
    var error by remember { mutableStateOf<String?>(null) }
    var busy by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    fun browse(value: String) {
        folder = value
        path = value
        error = null
    }
    AlertDialog(onDismissRequest = dismiss, title = { Text("从容器路径添加 EXE") }, text = {
        Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            OutlinedTextField(path, { path = it; error = null }, enabled = !busy, singleLine = true,
                label = { Text("选择或粘贴 EXE 完整路径") }, modifier = Modifier.fillMaxWidth())
            error?.let { Text(it, color = MaterialTheme.colorScheme.error) }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                for (drive in listOf("C", "D")) {
                    FilterChip(folder.startsWith(drive), { browse("$drive:\\") }, { Text(if (drive == "C") "C 盘" else "D 盘 · 共享") })
                }
                TextButton(onClick = { browse(folder.dropLast(1).substringBeforeLast('\\') + "\\") }, enabled = folder.length > 3) {
                    Text("上一级")
                }
            }
            key(folder) {
                val entries by produceState<List<WineEntry>?>(null) {
                    try {
                        value = withContext(Dispatchers.IO) { files.list(folder) }
                    } catch (e: CancellationException) {
                        throw e
                    } catch (e: Exception) {
                        value = emptyList()
                        error = e.localizedMessage ?: "读取目录失败"
                    }
                }
                val list = entries
                if (list == null) LinearProgressIndicator(Modifier.fillMaxWidth())
                else if (list.isEmpty()) WineHint("此目录没有子文件夹或 EXE 文件")
                else LazyColumn(Modifier.heightIn(max = 320.dp).weight(1f, fill = false), state = rememberLazyListState()) {
                    items(list, key = { it.name }) { entry ->
                        val next = folder + entry.name
                        Row(Modifier.fillMaxWidth().clickable(enabled = !busy) {
                            if (entry.directory) browse("$next\\") else { path = next; error = null }
                        }.heightIn(min = 48.dp).padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                            Text(entry.name, Modifier.weight(1f), color = if (path == next) MaterialTheme.colorScheme.primary else LocalContentColor.current)
                            if (entry.directory) Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, "打开文件夹")
                        }
                    }
                }
            }
            WineHint("只添加快捷方式。移动或删除原文件后需重新添加。")
        }
    }, confirmButton = {
        TextButton(enabled = !busy && path.isNotBlank() && !service.wineSessions.installing(id), onClick = {
            busy = true
            val input = path
            scope.launch {
                try {
                    val app = withContext(Dispatchers.IO) { files.executable(input) }
                    service.wineSessions.addShortcut(id, app.path)
                    dismiss()
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    error = e.localizedMessage ?: "无法添加此程序"
                } finally { busy = false }
            }
        }) { Text("添加到程序坞") }
    }, dismissButton = { TextButton(onClick = dismiss) { Text("取消") } })
}
