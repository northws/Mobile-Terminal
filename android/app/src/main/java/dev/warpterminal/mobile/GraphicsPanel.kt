package dev.warpterminal.mobile

import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalConfiguration
import androidx.activity.compose.LocalActivity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import kotlin.math.roundToInt

internal class GuiActions(val dock: () -> Unit, val shortcut: () -> Unit, val move: () -> Unit,
    val detached: Boolean = false)

@Composable
internal fun GraphicsPanel(tab: GraphicsTab, modifier: Modifier, service: TerminalService, actions: GuiActions,
    activate: (Int) -> Unit) {
    val appearance = LocalAppearance.current
    val touchpad = tab.touchpadOverride ?: appearance.touchpad
    val wineScale = tab.wineContainer?.let { service.wineSessions.profile(it).scale }
    val wayland = wineScale == null && service.backendChoice == LinuxBackendChoice.UML && service.uml.nativeWayland
    val activity = LocalActivity.current
    val configuration = LocalConfiguration.current
    val raster = if (wayland && activity != null && android.os.Build.VERSION.SDK_INT >= 30) {
        val bounds = activity.windowManager.currentWindowMetrics.bounds
        val maximum = activity.windowManager.maximumWindowMetrics.bounds
        umlRasterScale(configuration.densityDpi / 160f, activity.isInMultiWindowMode,
            bounds.width(), bounds.height(), maximum.width(), maximum.height())
    } else 0
    var view by remember { mutableStateOf<GraphicsView?>(null) }
    Box(modifier.fillMaxWidth()) {
        val error = tab.error
        when {
            error != null -> Text(error, Modifier.padding(16.dp), color = MaterialTheme.colorScheme.error)
            tab.pending -> Column(Modifier.align(Alignment.Center).padding(16.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Text("正在打开 ${tab.title}")
                LinearProgressIndicator(Modifier.fillMaxWidth())
            }
            else -> AndroidView(
                factory = { context ->
                    GraphicsView(context, tab.windowId, actions.detached,
                        if (wayland) activity?.window else null).also { view = it }
                },
                modifier = Modifier.fillMaxSize(), update = {
                    it.wineWindow = tab.wineContainer != null
                    it.winePad = tab.wineContainer?.let { id -> service.wineSessions.pad(id) }
                    it.wineDesktop = officeDesktopName(tab.title)
                    it.wineIme = tab.wineContainer?.let { id -> service.wineSessions.input(id) }
                    it.wineScale = tab.wineScaleOverride ?: wineScale ?: WineScale.SYSTEM
                    it.automaticIme = appearance.automaticIme
                    it.clipboardSync = appearance.clipboardSync
                    it.touchpad = touchpad
                    it.rasterScale = if (tab.nativeResolution) 0 else raster
                }, onRelease = { view = null },
            )
        }
        FloatingControls(tab) { dismiss ->
            var switcher by remember { mutableStateOf(false) }
            var scaling by remember { mutableStateOf(false) }
            if (scaling && wineScale != null) {
                DropdownMenuItem(text = { Text("返回窗口操作") }, onClick = { scaling = false })
                for (scale in listOf(null) + WineScale.entries) {
                    val label = scale?.label ?: "容器默认 · ${wineScale.label}"
                    DropdownMenuItem(text = { Text(if (tab.wineScaleOverride == scale) "✓  $label" else label) },
                        onClick = { tab.wineScaleOverride = scale; dismiss() })
                }
            } else if (switcher) {
                DropdownMenuItem(text = { Text("返回窗口操作") }, onClick = { switcher = false })
                service.labels().forEach { (id, title) ->
                    DropdownMenuItem(text = {
                        val suffix = if (service.windowFor(id) == null) "" else " · 独立窗口"
                        Text(title + suffix, Modifier.widthIn(max = 240.dp), maxLines = 1, overflow = TextOverflow.MiddleEllipsis)
                    }, enabled = id != tab.id, onClick = { dismiss(); activate(id) })
                }
            } else {
                DropdownMenuItem(text = { Text("显示软键盘") }, enabled = view != null,
                    onClick = { dismiss(); view?.showKeyboard() })
                DropdownMenuItem(text = { Text(if (touchpad) "切换到直接触控" else "切换到触控板模式") },
                    enabled = view != null, onClick = { tab.touchpadOverride = !touchpad; dismiss() })
                if (wineScale != null) DropdownMenuItem(
                    text = { Text("窗口缩放 · ${(tab.wineScaleOverride ?: wineScale).label}") },
                    enabled = view != null, onClick = { scaling = true })
                if (raster != 0) DropdownMenuItem(
                    text = { Text(if (tab.nativeResolution) "恢复自适应清晰度" else "使用原始清晰度") },
                    enabled = view != null, onClick = { tab.nativeResolution = !tab.nativeResolution; dismiss() })
                DropdownMenuItem(text = { Text("打开程序坞") }, onClick = { dismiss(); actions.dock() })
                DropdownMenuItem(text = { Text("切换会话") }, enabled = service.labels().size > 1,
                    onClick = { switcher = true })
                if (service.backendChoice == LinuxBackendChoice.TAWCROOT) DropdownMenuItem(text = { Text("创建桌面快捷方式") }, enabled = error == null,
                    onClick = { dismiss(); actions.shortcut() })
                DropdownMenuItem(text = { Text(if (actions.detached) "收回到主界面" else "在独立窗口打开") },
                    enabled = actions.detached || error == null, onClick = { dismiss(); actions.move() })
                DropdownMenuItem(text = { Text("隐藏悬浮按钮") }, onClick = {
                    dismiss()
                    tab.controlsHidden = true
                    view?.requestFocus()
                })
                DropdownMenuItem(text = { Text("关闭图形应用", color = MaterialTheme.colorScheme.error) },
                    onClick = { dismiss(); view?.requestFocus(); service.graphics.close(tab) })
            }
        }
    }
}

@Composable
private fun FloatingControls(tab: GraphicsTab, items: @Composable (dismiss: () -> Unit) -> Unit) {
    // The viewport already excludes system bars and the IME. Only the button participates in hit testing.
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val density = LocalDensity.current
        val button = with(density) { 48.dp.toPx() }
        val margin = with(density) { 12.dp.toPx() }
        val width = (constraints.maxWidth - button).coerceAtLeast(0f)
        val height = (constraints.maxHeight - button).coerceAtLeast(0f)
        val inset = minOf(margin, width / 2, height / 2)
        val y = inset + (height - inset * 2) * tab.controlsHeight
        if (tab.controlsHidden) {
            val hitWidth = 48.dp
            val x = if (tab.controlsAtStart) 0 else (constraints.maxWidth - with(density) { hitWidth.roundToPx() }).coerceAtLeast(0)
            Box(Modifier.absoluteOffset { IntOffset(x, y.roundToInt()) }.size(hitWidth, 48.dp)
                .clickable(role = Role.Button) { tab.controlsHidden = false }
                .semantics { contentDescription = "显示悬浮按钮" }, contentAlignment = Alignment.Center) {
                Surface(Modifier.size(8.dp, 40.dp), CircleShape, color = MaterialTheme.colorScheme.primaryContainer) {
                    Box(contentAlignment = Alignment.Center) {
                        Surface(Modifier.size(2.dp, 21.dp), shape = CircleShape, color = MaterialTheme.colorScheme.primary) {}
                    }
                }
            }
        } else {
            val position = Offset(if (tab.controlsAtStart) inset else width - inset, y)
            var drag by remember(width, height) { mutableStateOf<Offset?>(null) }
            Box(Modifier.absoluteOffset {
                val point = drag ?: position
                IntOffset(point.x.roundToInt(), point.y.roundToInt())
            }) {
                ToolbarMenuButton(button = { open ->
                    SmallFloatingActionButton(onClick = open, modifier = Modifier.size(48.dp).pointerInput(width, height, position) {
                        detectDragGestures(onDragCancel = { drag = null }, onDragEnd = {
                            drag?.let { point ->
                                tab.controlsAtStart = point.x < width / 2
                                tab.controlsHeight = ((point.y - inset) / (height - inset * 2).coerceAtLeast(1f)).coerceIn(0f, 1f)
                            }
                            drag = null
                        }) { change, delta ->
                            change.consume()
                            val next = (drag ?: position) + delta
                            drag = Offset(next.x.coerceIn(0f, width), next.y.coerceIn(0f, height))
                        }
                    }) {
                        Glyph(Symbol.More, "窗口操作")
                    }
                }, items = items)
            }
        }
    }
}
