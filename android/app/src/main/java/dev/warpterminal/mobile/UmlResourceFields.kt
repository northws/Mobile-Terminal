package dev.warpterminal.mobile

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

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
    var parallel by rememberSaveable(saved, running) { mutableStateOf(saved.parallelStub) }
    var sharedRam by rememberSaveable(saved, running) { mutableStateOf(saved.preferSharedRam) }
    val count = limits.number(cpus, limits.cpuRange)
    val canParallel = count != null && count in parallelCpuRange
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
        val host by produceState<UmlHostCpu?>(null, uml, running) {
            value = withContext(Dispatchers.IO) { UmlHostCpu.read() }
        }
        host?.let { sample ->
            val snapshot = sample.active?.let { "，当前未暂停 $it 核，策略上限 ${sample.ceiling} 核" }.orEmpty()
            Text("Android 在线 ${sample.online} 核$snapshot。编译可用 make -j$(uml-jobs)（需新版工具）。",
                style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        SwitchSetting("进程内多线程并行（实验）", parallel && canParallel, editable && canParallel,
            when {
                !canParallel -> "需要 2–8 个 CPU 核心和 seccomp 支持。"
                limits.cpuRange.last >= 4 -> "建议先试 4 核。并行会增加内存占用，仅用于可信程序。"
                else -> "并行会增加内存占用，仅用于可信程序。"
            }) { parallel = it }
        SwitchSetting("优先使用共享内存", sharedRam, editable,
            if (sharedRam) "减少反复写入时的磁盘回写。启动时内存不足或设备不支持会改用临时文件。"
            else "使用临时文件作为内存后备。") { sharedRam = it }
        if (running) {
            val status by produceState<UmlBootStatus?>(null, uml, saved) {
                while (uml.running()) {
                    val boot = uml.bootStatus()
                    value = boot
                    val snapshot = boot?.cpu
                    if (snapshot != null && (!saved.parallelStub || snapshot.online == 1 || snapshot.workerStarted ||
                            snapshot.fallback)) break
                    delay(2000)
                }
            }
            status?.let { boot ->
                val actual = boot.cpu
                val ram = when (boot.ram) {
                    "memfd" -> "，共享内存 (memfd)"
                    "file" -> "，临时文件后备"
                    else -> ""
                }
                val detail = when {
                    actual.mode == "ptrace" -> "，仅支持单核"
                    !saved.parallelStub -> ""
                    actual.online == 1 -> "，进程内并行不可用"
                    actual.fallback -> "，有进程回退到串行执行"
                    actual.workerStarted -> "，已启动并行线程池"
                    else -> "，尚未检测到并行线程池"
                }
                Text("本次启动：${actual.online} 核在线，${actual.mode}$detail$ram", style = MaterialTheme.typography.bodyMedium)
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
        actions(if (count != null && mib != null && gib != null)
            UmlResources(count, mib, gib, parallel && canParallel, sharedRam) else null)
    }
}
