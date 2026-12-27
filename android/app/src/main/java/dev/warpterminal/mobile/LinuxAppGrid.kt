package dev.warpterminal.mobile

import android.graphics.Bitmap
import android.util.LruCache
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.*
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

internal enum class Symbol { Settings, Search, Add, Back, More, Clear }

@Composable
internal fun Glyph(symbol: Symbol, description: String? = null) {
    val image = when (symbol) {
        Symbol.Settings -> Icons.Default.Settings
        Symbol.Search -> Icons.Default.Search
        Symbol.More -> Icons.Default.MoreVert
        Symbol.Add -> Icons.Default.Add
        Symbol.Clear -> Icons.Default.Clear
        Symbol.Back -> Icons.AutoMirrored.Filled.ArrowBack
    }
    Icon(image, description)
}

internal enum class Builtin(val title: String, val monogram: String, val tint: Color) {
    Bash("Bash", ">_", Color(0xFF7DD3FC)),
    OpenCode("OpenCode 终端版", "OC", Color(0xFFC3B9FE)),
    Vim("Vim", "V", Color(0xFF8BD588)),
    Command("自定义命令", "{ }", Color(0xFFFFC37B)),
    Mousepad("Mousepad", "M", Color(0xFF89DCD4)),
    Chromium("Chromium", "Cr", Color(0xFF8BD588)),
    ChromiumGpu("Chromium GPU", "Cr", Color(0xFF85D9C2)),
    Virgl("VirGL 加速", "3D", Color(0xFF85D9C2)),
    Docker("Docker", "D", Color(0xFF78A9FF)),
}

// An older disk may still send an empty icon. Match the desktop ID digest
// used by uml-desktop so localized names do not affect the fallback.
private fun desktopId(name: String) = java.security.MessageDigest.getInstance("SHA-256")
    .digest(name.toByteArray()).joinToString("") { "%02x".format(it) }
private val konsoleId = desktopId("org.kde.konsole.desktop")
private val settingsIds = setOf(desktopId("kdesystemsettings.desktop"), desktopId("systemsettings.desktop"),
    desktopId("org.kde.systemsettings.desktop"))

@Composable
private fun DesktopIconFallback(app: LinuxApp) {
    val terminal = app.umlPng != null && app.id == konsoleId
    val settings = app.umlPng != null && app.id in settingsIds
    Surface(Modifier.size(56.dp), shape = MaterialTheme.shapes.large,
        color = if (terminal) Color(0xFF263445) else MaterialTheme.colorScheme.primaryContainer) {
        Box(contentAlignment = Alignment.Center) {
            when {
                terminal -> Canvas(Modifier.size(32.dp)) {
                    val unit = size.width / 32
                    fun point(x: Int, y: Int) = androidx.compose.ui.geometry.Offset(x * unit, y * unit)
                    drawLine(Color.White, point(3, 8), point(12, 16), 3 * unit, StrokeCap.Round)
                    drawLine(Color.White, point(12, 16), point(3, 24), 3 * unit, StrokeCap.Round)
                    drawLine(Color(0xFF7DD3FC), point(16, 24), point(29, 24), 3 * unit, StrokeCap.Round)
                }
                settings -> Icon(Icons.Default.Settings, null, Modifier.size(36.dp))
                else -> Text(app.name.take(1).uppercase(), Modifier.clearAndSetSemantics {},
                    style = MaterialTheme.typography.titleLarge)
            }
        }
    }
}

@Composable
private fun BuiltinIcon(entry: Builtin) {
    val tint = entry.tint
    Box(Modifier.size(56.dp).background(tint, MaterialTheme.shapes.large),
        contentAlignment = Alignment.Center) {
        val color = Color(0xFF131F29)
        if (entry == Builtin.OpenCode) {
            Box(Modifier.size(27.dp, 32.dp).border(5.dp, color, RoundedCornerShape(7.dp)), contentAlignment = Alignment.BottomCenter) {
                Spacer(Modifier.padding(bottom = 5.dp).size(17.dp, 9.dp).background(color.copy(alpha = .48f)))
            }
        } else {
            Text(entry.monogram, fontSize = 23.sp, fontFamily = androidx.compose.ui.text.font.FontFamily.Monospace,
                color = color, fontWeight = FontWeight.Bold, modifier = Modifier.clearAndSetSemantics {})
        }
    }
}

@Composable
private fun AppTile(title: String, enabled: Boolean = true, open: () -> Unit,
    menu: (@Composable (dismiss: () -> Unit) -> Unit)? = null, icon: @Composable () -> Unit) {
    if (menu == null) TileButton(title, enabled, open, null, icon)
    else ToolbarMenuButton(button = { show ->
        val keyboard = LocalSoftwareKeyboardController.current
        TileButton(title, enabled, open, { keyboard?.hide(); show() }, icon)
    }, items = menu)
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun TileButton(title: String, enabled: Boolean, open: () -> Unit, hold: (() -> Unit)?, icon: @Composable () -> Unit) {
    Column(Modifier.fillMaxWidth().clip(MaterialTheme.shapes.large).combinedClickable(enabled = enabled,
        role = Role.Button, onClick = open, onLongClick = hold, onLongClickLabel = hold?.let { "应用选项" })
        .padding(horizontal = 3.dp, vertical = 10.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        icon()
        Spacer(Modifier.height(8.dp))
        Text(title, textAlign = TextAlign.Center, minLines = 2, maxLines = 2, overflow = TextOverflow.Ellipsis,
            color = LocalContentColor.current.copy(alpha = if (enabled) 1f else .45f), style = MaterialTheme.typography.labelLarge)
    }
}

@Composable
private fun DisplayChoice(label: String, active: Boolean, enabled: Boolean = true, select: () -> Unit) {
    DropdownMenuItem(text = { Text(label) }, enabled = enabled, onClick = select,
        modifier = Modifier.semantics { selected = active },
        trailingIcon = { if (active) Icon(Icons.Default.Check, null, tint = MaterialTheme.colorScheme.primary) })
}

@Composable
private fun DisplayMenuHeader(title: String, hint: String?) {
    Column(Modifier.widthIn(min = 220.dp, max = 280.dp).padding(horizontal = 16.dp, vertical = 8.dp)) {
        Text(title, style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Text("图形显示方式 · 下次启动生效", style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant)
        if (hint != null) Text(hint, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.primary)
    }
    HorizontalDivider()
}

@Composable
private fun UmlDisplayMenu(title: String, action: UmlAction, key: String?, uml: UmlEnvironment,
    prefs: LaunchPreferences, dismiss: () -> Unit, hint: DesktopRendering = DesktopRendering.DEFAULT) {
    val current = prefs.dockMode(action, key)
    val browser = action == UmlAction.CHROMIUM || action == UmlAction.CHROMIUMGPU
    DisplayMenuHeader(title, when {
        hint == DesktopRendering.BLOCKED -> "启动项使用包装器、D-Bus 或已禁用 GPU，仅支持默认方式"
        !uml.nativeWayland -> "请在图形与显示中选择 Wayland"
        !uml.vulkanIcd -> "Vulkan 需先开启客体 Vulkan ICD"
        browser -> "Vulkan 仅加速 WebGL"
        else -> null
    })
    for (mode in action.dockModes) {
        val label = when {
            browser && mode == DockRendering.VIRGL -> "ANGLE · VirGL"
            mode == DockRendering.DEFAULT && action == UmlAction.CHROMIUMGPU -> "默认（GPU 加速）"
            mode == DockRendering.DEFAULT && action == UmlAction.CHROMIUM -> "默认（软件渲染）"
            mode == DockRendering.DEFAULT && hint == DesktopRendering.SOFTWARE -> "默认（软件渲染）"
            else -> mode.label
        }
        val supported = mode == DockRendering.DEFAULT || hint != DesktopRendering.BLOCKED
        DisplayChoice(label, mode == current, supported && mode.available(uml.nativeWayland, uml.vulkanIcd)) {
            prefs.setDockMode(action, key, mode)
            dismiss()
        }
    }
}

@Composable
private fun TawcDisplayMenu(app: LinuxApp, graphics: GraphicsSessions, dismiss: () -> Unit) {
    val prefs = graphics.launchPreferences
    val modes = when {
        app.electron != null -> listOf(ChromiumRendering.SOFTWARE)
        app.isDebianChromium -> graphics.acceleration.renderingChoices()
        else -> listOf(ChromiumRendering.AUTOMATIC, ChromiumRendering.SOFTWARE)
    }
    DisplayMenuHeader(app.displayName, when {
        app.electron != null -> "此兼容入口仅支持软件渲染"
        !graphics.acceleration.automatic -> "全局硬件加速已关闭"
        else -> null
    })
    val current = prefs.tawcMode(app)
    for (mode in modes) DisplayChoice(mode.label, mode == current) {
        prefs.setTawcMode(app, mode)
        dismiss()
    }
}

internal fun List<LinuxApp>.distinctLaunchers(): List<LinuxApp> {
    val seen = mutableSetOf<Pair<String, ElectronLaunch>>()
    return filter { app -> app.electron?.let { seen.add(app.name to it) } ?: true }
}

@Composable
internal fun DockRemoval(name: String, cancel: () -> Unit, remove: () -> Unit) {
    AlertDialog(onDismissRequest = cancel, title = { Text("从程序坞移除？") },
        text = { Text("仅移除「$name」的入口。应用和文件会保留，正在运行的窗口不受影响。") },
        confirmButton = { TextButton(onClick = remove) { Text("移除") } },
        dismissButton = { TextButton(onClick = cancel) { Text("取消") } })
}

@Composable
internal fun Dock(apps: List<LinuxApp>?, scanFailed: Boolean, retry: () -> Unit, graphics: GraphicsSessions, uml: UmlEnvironment?,
    terminalAvailable: Boolean, builtin: (Builtin) -> Unit, open: (LinuxApp) -> Unit, modifier: Modifier,
    builtins: List<Builtin> = Builtin.entries) {
    var query by rememberSaveable { mutableStateOf("") }
    val filter = query.trim()
    val prefs = graphics.launchPreferences
    val hidden = prefs.hiddenApps(uml != null)
    var remove by remember(uml) { mutableStateOf<Pair<String, String>?>(null) }
    remove?.let { (key, title) ->
        DockRemoval(title, { remove = null }) {
            prefs.setHiddenApps(uml != null, hidden + key)
            remove = null
        }
    }
    val entries = remember(builtins, filter, hidden) { builtins.filter {
        "builtin:${it.name}" !in hidden && it.title.contains(filter, ignoreCase = true)
    } }
    val bundled = remember(apps) { apps.orEmpty().filter { it.umlBuiltin != null } }
    val matching = remember(apps, filter, hidden) { apps.orEmpty().distinctLaunchers().filter {
        it.umlBuiltin == null && it.id !in hidden && it.displayName.contains(filter, ignoreCase = true)
    } }
    Column(modifier.padding(horizontal = 12.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        Surface(Modifier.padding(vertical = 12.dp).widthIn(max = 640.dp).fillMaxWidth(),
            shape = MaterialTheme.shapes.extraLarge, color = MaterialTheme.colorScheme.surfaceContainerHigh) {
            TextField(query, { query = it }, placeholder = { Text("搜索应用") }, singleLine = true,
                leadingIcon = { Glyph(Symbol.Search) },
                trailingIcon = { if (query.isNotEmpty()) IconButton(onClick = { query = "" }) { Glyph(Symbol.Clear, "清空搜索") } },
                colors = TextFieldDefaults.colors(focusedContainerColor = Color.Transparent,
                    unfocusedContainerColor = Color.Transparent, focusedIndicatorColor = Color.Transparent,
                    unfocusedIndicatorColor = Color.Transparent))
        }
        if (hidden.isNotEmpty()) TextButton(onClick = { prefs.setHiddenApps(uml != null, emptySet()) }) {
            Text("恢复已移除的应用（${hidden.size}）")
        }
        if (!terminalAvailable) Text("已打开 8 个终端，请先关闭一个终端再新建。", style = MaterialTheme.typography.bodySmall)
        if (scanFailed) TextButton(onClick = retry) { Text("读取图形应用失败，点击重试") }
        else if (apps == null) LinearProgressIndicator(Modifier.fillMaxWidth(.45f))
        if (apps != null && matching.isEmpty() && entries.isEmpty()) Text("未找到匹配的应用", Modifier.padding(16.dp))
        LinuxAppGrid(matching, graphics.appIcons, Modifier.widthIn(max = 1120.dp).fillMaxWidth().weight(1f),
            open, entries, terminalAvailable, builtin, bundled, graphics, uml) { key, title -> remove = key to title }
    }
}

@Composable
internal fun LinuxAppGrid(apps: List<LinuxApp>, icons: ShortcutIcon, modifier: Modifier,
    open: (LinuxApp) -> Unit, builtins: List<Builtin> = emptyList(), terminalAvailable: Boolean = true,
    builtin: (Builtin) -> Unit = {}, builtinApps: List<LinuxApp> = emptyList(),
    dockGraphics: GraphicsSessions? = null, uml: UmlEnvironment? = null, remove: ((String, String) -> Unit)? = null) {
    val pixels = with(LocalDensity.current) { 56.dp.roundToPx().coerceAtMost(256) }
    val cache = remember(icons, pixels) { LruCache<LinuxApp, Bitmap>(64) }
    val builtinCache = uml?.desktop?.icons ?: remember { LruCache<String, Bitmap>(12) }
    val visibleApps = remember(apps) { apps.distinctLaunchers() }
    LazyVerticalGrid(columns = GridCells.Adaptive(if (LocalAppearance.current.compactDock) 88.dp else 112.dp), modifier = modifier, contentPadding = PaddingValues(vertical = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        items(builtins, key = { it }) { entry ->
            val source = when (entry) {
                Builtin.ChromiumGpu -> Builtin.Chromium
                else -> entry
            }
            val sourceApp = builtinApps.firstOrNull { it.umlBuiltin == source }
            val iconKey = sourceApp?.umlIconKey
            val bitmap by produceState<Bitmap?>(iconKey?.let(builtinCache::get), iconKey, builtinCache) {
                value = iconKey?.let { key -> builtinCache.get(key) ?: withContext(Dispatchers.Default) {
                    sourceApp.umlPng?.let(::decodeUmlIcon)?.also { builtinCache.put(key, it) }
                } }
            }
            val action = when (entry) {
                Builtin.Chromium -> UmlAction.CHROMIUM
                Builtin.ChromiumGpu -> UmlAction.CHROMIUMGPU
                Builtin.Mousepad -> UmlAction.MOUSEPAD
                else -> null
            }
            AppTile(entry.title, terminalAvailable || entry !in listOf(Builtin.Bash, Builtin.OpenCode, Builtin.Vim, Builtin.Command),
                open = { builtin(entry) }, menu = if (dockGraphics == null) null else { dismiss ->
                    if (uml != null && action != null) {
                        UmlDisplayMenu(entry.title, action, null, uml, dockGraphics.launchPreferences, dismiss)
                    }
                    if (remove != null) DropdownMenuItem(text = { Text("从程序坞移除") }, onClick = {
                        dismiss()
                        remove("builtin:${entry.name}", entry.title)
                    })
                }) {
                val icon = bitmap
                if (icon == null) BuiltinIcon(entry)
                else Image(remember(icon) { icon.asImageBitmap() }, contentDescription = null, modifier = Modifier.size(56.dp))
            }
        }
        items(visibleApps, key = LinuxApp::id) { app ->
            val iconKey = app.umlIconKey
            val bitmap = when {
                iconKey != null -> produceState(builtinCache.get(iconKey), iconKey, builtinCache) {
                    value = builtinCache.get(iconKey) ?: withContext(Dispatchers.Default) {
                        app.umlPng?.let(::decodeUmlIcon)?.also { builtinCache.put(iconKey, it) }
                    }
                }.value
                app.umlPng != null -> null
                else -> produceState(cache.get(app), cache, app) {
                    value = cache.get(app) ?: withContext(Dispatchers.IO) {
                        icons.load(app, null, pixels)?.also { cache.put(app, it) }
                    }
                }.value
            }
            AppTile(app.displayName, open = { open(app) }, menu = if (dockGraphics == null) null else { dismiss ->
                if (uml != null) UmlDisplayMenu(app.displayName, UmlAction.DESKTOP, app.id, uml, dockGraphics.launchPreferences, dismiss, app.desktopRendering)
                else TawcDisplayMenu(app, dockGraphics, dismiss)
                if (remove != null) DropdownMenuItem(text = { Text("从程序坞移除") }, onClick = {
                    dismiss()
                    remove(app.id, app.displayName)
                })
            }) {
                val icon = bitmap
                if (icon != null) Image(remember(icon) { icon.asImageBitmap() }, contentDescription = null, modifier = Modifier.size(56.dp))
                else DesktopIconFallback(app)
            }
        }
    }
}
