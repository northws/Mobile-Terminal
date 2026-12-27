package dev.warpterminal.mobile

import android.content.Context
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp

internal class LaunchPreferences(context: Context, preferencesName: String = "graphics-launch") {
    private val prefs = context.getSharedPreferences(preferencesName, Context.MODE_PRIVATE)
    private val approvals = mutableStateMapOf<String, String>().apply {
        prefs.all.forEach { (key, value) -> if (key.startsWith("allow:") && value is String) put(key, value) }
    }
    private val hidden = mutableStateMapOf<Boolean, Set<String>>().apply {
        for (uml in listOf(true, false)) put(uml, prefs.getStringSet(hiddenKey(uml), null).orEmpty())
    }

    private fun hiddenKey(uml: Boolean) = if (uml) "hidden:uml" else "hidden:tawcroot"
    fun hiddenApps(uml: Boolean) = hidden[uml].orEmpty()
    fun setHiddenApps(uml: Boolean, apps: Set<String>) {
        hidden[uml] = apps
        prefs.edit().putStringSet(hiddenKey(uml), apps).apply()
    }

    var chromium by mutableStateOf(ChromiumRendering.entries.find { it.name == prefs.getString("rendering", null) }
        ?: ChromiumRendering.AUTOMATIC)
        private set

    fun setRendering(mode: ChromiumRendering) {
        chromium = mode
        prefs.edit().putString("rendering", mode.name).apply()
    }

    fun dockMode(action: UmlAction, key: String?): DockRendering {
        val wire = prefs.getString("uml:${action.dockId(key)}", null)
        return action.dockModes.firstOrNull { it.wire == wire } ?: DockRendering.DEFAULT
    }

    fun setDockMode(action: UmlAction, key: String?, mode: DockRendering) {
        require(mode in action.dockModes)
        prefs.edit().putString("uml:${action.dockId(key)}", mode.wire.ifEmpty { null }).apply()
    }

    fun tawcMode(app: LinuxApp) = when {
        app.isDebianChromium -> chromium
        app.electron != null || prefs.getBoolean("software:${app.id}", false) -> ChromiumRendering.SOFTWARE
        else -> ChromiumRendering.AUTOMATIC
    }

    fun setTawcMode(app: LinuxApp, mode: ChromiumRendering) {
        if (app.isDebianChromium) setRendering(mode)
        else if (mode == ChromiumRendering.SOFTWARE) prefs.edit().putBoolean("software:${app.id}", true).apply()
        else prefs.edit().remove("software:${app.id}").apply()
    }

    fun approved(app: LinuxApp) = app.launchIdentity != null && approvals["allow:${app.desktopFile}"] == app.launchIdentity

    fun rememberChoice(app: LinuxApp, allow: Boolean) {
        val key = "allow:${app.desktopFile}"
        val value = app.launchIdentity.takeIf { allow }
        if (value != null) approvals[key] = value else approvals.remove(key)
        prefs.edit().putString(key, value).apply()
    }
}

internal val ChromiumRendering.label get() = when (this) {
    ChromiumRendering.AUTOMATIC -> "自动选择"
    ChromiumRendering.XWAYLAND_COMPOSITING -> "XWayland 硬件合成"
    ChromiumRendering.SOFTWARE_COMPOSITING -> "软件合成（保留 WebGL 加速）"
    ChromiumRendering.WEBGL2 -> "仅 WebGL 2 硬件加速"
    ChromiumRendering.SOFTWARE -> "完全软件渲染"
}

internal fun GraphicsAcceleration.renderingChoices(): List<ChromiumRendering> = buildList {
    add(ChromiumRendering.AUTOMATIC)
    val probe = result(GpuPath.CHROMIUM)?.takeIf { automatic && it.hardware }
    val primary = probe?.chromiumBackend?.takeIf(::canProbeChromium)
    if (probe?.webGl2Only == true) {
        if (primary != null) add(ChromiumRendering.WEBGL2)
    } else {
        if (probe?.xwaylandCompositor?.let(::canProbeChromium) == true ||
            primary?.gpuCompositing == true && primary.display == GpuPath.X11) add(ChromiumRendering.XWAYLAND_COMPOSITING)
        if (probe?.softwareCompositor?.let(::canProbeChromium) == true || primary?.gpuCompositing == false)
            add(ChromiumRendering.SOFTWARE_COMPOSITING)
    }
    add(ChromiumRendering.SOFTWARE)
}

@Composable
internal fun RenderingOptions(gpu: GraphicsAcceleration, selection: ChromiumRendering, choose: (ChromiumRendering) -> Unit) {
    val modes = gpu.renderingChoices()
    modes.forEach { mode ->
        val selected = mode == selection
        Row(Modifier.fillMaxWidth().toggleable(selected, role = Role.RadioButton, onValueChange = { choose(mode) })
            .heightIn(min = 48.dp), verticalAlignment = Alignment.CenterVertically) {
            RadioButton(selected, onClick = null)
            Text(mode.label, Modifier.padding(start = 12.dp))
        }
    }
    if (selection !in modes) Text("${selection.label}目前不可用，启动时将使用回退路径。",
        style = MaterialTheme.typography.bodySmall)
    if (!gpu.automatic) Text("全局已启用软件渲染", style = MaterialTheme.typography.bodySmall)
}

/** Both the dock and pinned shortcuts pass the freshly scanned desktop entry through this gate. */
@Composable
internal fun GraphicsLaunchConfirmation(app: LinuxApp, graphics: GraphicsSessions,
    preferred: ChromiumRendering = ChromiumRendering.AUTOMATIC, cancel: () -> Unit, launch: (ChromiumRendering) -> Unit) {
    val preferences = graphics.launchPreferences
    val initial = when {
        app.electron != null -> ChromiumRendering.SOFTWARE
        preferred != ChromiumRendering.AUTOMATIC -> preferred
        else -> preferences.chromium
    }
    if (preferences.approved(app)) {
        LaunchedEffect(app) { launch(initial) }
        return
    }
    var rememberApp by rememberSaveable(app.id) { mutableStateOf(false) }
    var rendering by rememberSaveable(app.id) { mutableStateOf(initial) }
    AlertDialog(onDismissRequest = cancel,
        title = { Text("以兼容模式启动 ${app.displayName}？") },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(if (app.electron != null) "将关闭此应用的 Electron 沙箱，在 Wayland 下使用软件渲染。请只打开可信内容。"
                    else "将关闭 Chromium 沙箱，并使用独立的浏览器配置。请只打开可信页面。")
                if (app.isDebianChromium) RenderingOptions(graphics.acceleration, rendering) { rendering = it }
                if (app.launchIdentity != null) {
                    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).toggleable(rememberApp, role = Role.Checkbox,
                        onValueChange = { rememberApp = it }), verticalAlignment = Alignment.CenterVertically) {
                        Checkbox(rememberApp, onCheckedChange = null)
                        Text("记住此应用的选择", Modifier.padding(start = 12.dp))
                    }
                }
            }
        },
        confirmButton = { TextButton(onClick = {
            if (rememberApp) {
                if (app.isDebianChromium && preferred == ChromiumRendering.AUTOMATIC) preferences.setRendering(rendering)
                preferences.rememberChoice(app, true)
            }
            launch(rendering)
        }) { Text("兼容启动") } },
        dismissButton = { TextButton(onClick = cancel) { Text("取消") } })
}
