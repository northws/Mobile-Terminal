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
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

@Composable
internal fun WineDriverSettings(service: TerminalService, profile: WineProfile, editable: Boolean,
    start: (Intent) -> Unit, save: (WineProfile) -> Unit) {
    val sessions = service.wineSessions
    val builds by produceState(emptyMap<WineDriver, List<WineDriverBuild>>(), sessions.driverRevision) {
        value = withContext(Dispatchers.IO) { WineDriver.entries.associateWith { service.wine.drivers.list(it) } }
    }
    val turnip = WineTurnip.entries.reversed().associate { it.name to "${it.version} · 内置" } +
        builds[WineDriver.TURNIP].orEmpty().associate { it.key to it.label }
    WineChoice("Turnip 驱动", profile.turnipBuild.ifEmpty { profile.turnip.name }, turnip.keys.toList(), editable,
        { turnip[it] ?: "版本缺失" }) { key ->
        val builtin = WineTurnip.entries.firstOrNull { it.name == key }
        save(if (builtin != null) profile.copy(turnip = builtin, turnipBuild = "") else profile.copy(turnipBuild = key))
    }
    WineToggle("Vulkan · Turnip", profile.usesTurnip, editable && !profile.gpu && profile.gl != WineGl.ZINK) {
        save(profile.copy(vulkan = it))
    }
    if (profile.display == WineDisplay.X11) {
        val drm = service.wine.freedrenoAvailable
        WineChoice("OpenGL", profile.gl, WineGl.entries, editable, { it.label }, { it != WineGl.FREEDRENO || drm }) {
            save(profile.copy(gl = it))
        }
        if (profile.gl != WineGl.DEFAULT) {
            val gl = mapOf("" to "22.3.6 · 内置") + builds[WineDriver.GL].orEmpty().associate { it.key to it.label }
            WineChoice("Mesa Xlib 驱动", profile.glBuild, gl.keys.toList(), editable, { gl[it] ?: "版本缺失" }) {
                save(profile.copy(glBuild = it))
            }
        }
        WineHint(if (drm) "Freedreno 需要兼容的 MSM DRM 设备。Zink 通过 Turnip 使用 Adreno GPU。"
            else "本机没有可用的 MSM DRM 渲染节点。Adreno 硬件加速可选 Zink，软件渲染可选 softpipe。")
    } else WineHint("原生 Wayland 支持 Vulkan。Mesa Xlib 的 OpenGL 选项需要 XWayland。")
    var open by rememberSaveable { mutableStateOf(false) }
    var type by rememberSaveable { mutableStateOf(WineDriver.TURNIP) }
    var digest by rememberSaveable { mutableStateOf("") }
    var url by remember { mutableStateOf("") }
    val verified = digest.matches(Regex("[a-f0-9]{64}"))
    fun install(uri: Uri) {
        open = false
        start(Intent(TerminalService.WINE_DRIVER).setData(uri).putExtra(TerminalService.APP_ID, type.name)
            .putExtra(TerminalService.DRIVER_HASH, digest))
        url = ""
        digest = ""
    }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null && verified) install(uri)
    }
    TextButton(enabled = editable && !sessions.driverTask, onClick = { open = !open }) {
        Text(if (open) "收起驱动更新" else "更新驱动")
    }
    if (open) {
        WineChoice("更新组件", type, WineDriver.entries, editable, { it.label }) { type = it; digest = ""; url = "" }
        WineHint("仅使用可信来源的 ARM64 Linux glibc ${type.library}。驱动可执行代码，校验值请从发布者获取。安装后需手动选择版本，保留内置驱动。")
        OutlinedTextField(digest, { digest = it.trim().lowercase() }, label = { Text("SHA-256") },
            isError = digest.isNotEmpty() && !verified, modifier = Modifier.fillMaxWidth(), singleLine = true)
        OutlinedTextField(url, { url = it.trim() }, label = { Text("HTTPS 驱动直链（本地导入可留空）") },
            modifier = Modifier.fillMaxWidth(), singleLine = true)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            FilledTonalButton(enabled = verified && editable && url.startsWith("https://") && !sessions.driverTask,
                onClick = { install(Uri.parse(url)) }) { Text("下载并校验") }
            TextButton(enabled = verified && editable && !sessions.driverTask,
                onClick = { picker.launch(arrayOf("*/*")) }) { Text("导入文件") }
        }
    }
    sessions.driverStatus?.let { WineHint(it) }
}
