package dev.warpterminal.mobile

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp

@Composable
internal fun UmlResourceFields(uml: UmlEnvironment, enabled: Boolean = true,
    actions: @Composable (UmlResources?) -> Unit) {
    val saved = uml.resources
    val limits = uml.limits
    val running = uml.running()
    val editable = !running && enabled
    val minimum = remember(saved, running) { uml.minimumDiskGiB }
    val canGrow = remember(saved, running) { uml.supportsGrowth }
    val range = minimum..if (canGrow) diskRange.last else minimum
    var cpus by rememberSaveable(saved, running) { mutableStateOf(saved.cpus.toString()) }
    var memory by rememberSaveable(saved, running) { mutableStateOf(saved.memoryMiB.toString()) }
    var disk by rememberSaveable(saved, running) { mutableStateOf(saved.diskGiB.toString()) }
    val count = limits.number(cpus, limits.cpuRange)
    val mib = limits.number(memory, limits.memoryRange)
    val gib = limits.number(disk, range)
    @Composable
    fun field(label: String, value: String, bounds: IntRange, valid: Boolean, modifier: Modifier, edit: (String) -> Unit) {
        OutlinedTextField(value = value, onValueChange = edit, modifier = modifier,
            label = { Text(label) }, enabled = editable && bounds.first != bounds.last,
            singleLine = true, isError = !valid,
            supportingText = { Text(if (bounds.first == bounds.last) "固定为 ${bounds.first}" else
                (if (valid) "" else "请输入整数 ") + "${bounds.first}–${bounds.last}") },
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number))
    }
    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        BoxWithConstraints {
            if (maxWidth >= 440.dp) {
                Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    field("CPU 核心数", cpus, limits.cpuRange, count != null, Modifier.weight(1f)) { cpus = it }
                    field("内存 (MiB)", memory, limits.memoryRange, mib != null, Modifier.weight(1f)) { memory = it }
                    field("磁盘 (GiB)", disk, range, gib != null, Modifier.weight(1f)) { disk = it }
                }
            } else {
                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        field("CPU 核心数", cpus, limits.cpuRange, count != null, Modifier.weight(1f)) { cpus = it }
                        field("内存 (MiB)", memory, limits.memoryRange, mib != null, Modifier.weight(1f)) { memory = it }
                    }
                    field("虚拟磁盘 (GiB)", disk, range, gib != null, Modifier.fillMaxWidth()) { disk = it }
                }
            }
        }
        val hint = when {
            running -> "请先关闭 UML 再调整资源。"
            !canGrow -> "旧盘需先更新启动脚本并启动一次，才能扩容。"
            mib != null && mib > limits.memoryRange.last * 3L / 4 -> "请为 Android 留出内存。"
            else -> "磁盘按需占用空间，扩容后不能缩小。"
        }
        Text(hint, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        if (uml.growthFailed) Text("上次扩容未完成，请检查可用空间后重启 UML。", color = MaterialTheme.colorScheme.error)
        actions(if (count != null && mib != null && gib != null) UmlResources(count, mib, gib) else null)
    }
}
