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
internal fun UmlResourceFields(uml: UmlEnvironment, actions: @Composable (UmlResources?) -> Unit) {
    val saved = uml.resources
    val limits = uml.limits
    val running = uml.running()
    var cpus by rememberSaveable(saved, running) { mutableStateOf(saved.cpus.toString()) }
    var memory by rememberSaveable(saved, running) { mutableStateOf(saved.memoryMiB.toString()) }
    val count = limits.number(cpus, limits.cpuRange)
    val mib = limits.number(memory, limits.memoryRange)
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            @Composable
            fun RowScope.field(label: String, value: String, range: IntRange, valid: Boolean, edit: (String) -> Unit) {
                OutlinedTextField(
                    value = value, onValueChange = edit, modifier = Modifier.weight(1f),
                    label = { Text(label) }, enabled = !running, singleLine = true, isError = !valid,
                    supportingText = { Text((if (valid) "" else "请输入整数 ") + "${range.first}–${range.last}") },
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                )
            }
            field("CPU 核心数", cpus, limits.cpuRange, count != null) { cpus = it }
            field("内存 (MiB)", memory, limits.memoryRange, mib != null) { memory = it }
        }
        Text(when {
            running -> "正常关闭 UML 后可调整核心数和内存。"
            mib != null && mib > limits.memoryRange.last * 3L / 4 -> "请为 Android 留出内存。内存不足时系统可能终止 UML。"
            count != null && count > 1 -> "多核需要 seccomp 支持。使用 ptrace 时自动以单核启动。"
            else -> "1024 MiB = 1 GiB。多核适合并行运行多个进程。"
        }, style = MaterialTheme.typography.bodySmall)
    }
    actions(if (count != null && mib != null) UmlResources(count, mib) else null)
}
