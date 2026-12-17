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
import androidx.compose.ui.semantics.Role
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
private fun AppTile(title: String, enabled: Boolean = true, open: () -> Unit, icon: @Composable () -> Unit) {
    Column(Modifier.clip(MaterialTheme.shapes.large).clickable(enabled = enabled, role = Role.Button, onClick = open)
        .padding(horizontal = 3.dp, vertical = 10.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        icon()
        Spacer(Modifier.height(8.dp))
        Text(title, textAlign = TextAlign.Center, minLines = 2, maxLines = 2, overflow = TextOverflow.Ellipsis,
            color = LocalContentColor.current.copy(alpha = if (enabled) 1f else .45f), style = MaterialTheme.typography.labelLarge)
    }
}

internal fun List<LinuxApp>.distinctLaunchers(): List<LinuxApp> {
    val seen = mutableSetOf<Pair<String, ElectronLaunch>>()
    return filter { app -> app.electron?.let { seen.add(app.name to it) } ?: true }
}

@Composable
internal fun Dock(apps: List<LinuxApp>?, scanFailed: Boolean, retry: () -> Unit, graphics: GraphicsSessions,
    terminalAvailable: Boolean, builtin: (Builtin) -> Unit, open: (LinuxApp) -> Unit, modifier: Modifier,
    builtins: List<Builtin> = Builtin.entries) {
    var query by rememberSaveable { mutableStateOf("") }
    val filter = query.trim()
    val entries = remember(builtins, filter) { builtins.filter { it.title.contains(filter, ignoreCase = true) } }
    val bundled = remember(apps) { apps.orEmpty().filter { it.umlBuiltin != null } }
    val matching = remember(apps, filter) { apps.orEmpty().filter {
        it.umlBuiltin == null && it.displayName.contains(filter, ignoreCase = true)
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
        if (!terminalAvailable) Text("已打开 8 个终端，请先关闭一个终端再新建。", style = MaterialTheme.typography.bodySmall)
        if (scanFailed) TextButton(onClick = retry) { Text("读取图形应用失败，点击重试") }
        else if (apps == null) LinearProgressIndicator(Modifier.fillMaxWidth(.45f))
        if (apps != null && matching.isEmpty() && entries.isEmpty()) Text("未找到匹配的应用", Modifier.padding(16.dp))
        LinuxAppGrid(matching, graphics.appIcons, Modifier.widthIn(max = 1120.dp).fillMaxWidth().weight(1f),
            open, entries, terminalAvailable, builtin, bundled)
    }
}

@Composable
internal fun LinuxAppGrid(apps: List<LinuxApp>, icons: ShortcutIcon, modifier: Modifier,
    open: (LinuxApp) -> Unit, builtins: List<Builtin> = emptyList(), terminalAvailable: Boolean = true,
    builtin: (Builtin) -> Unit = {}, builtinApps: List<LinuxApp> = emptyList()) {
    val pixels = with(LocalDensity.current) { 56.dp.roundToPx().coerceAtMost(256) }
    val cache = remember(icons, pixels) { LruCache<LinuxApp, Bitmap>(64) }
    val builtinCache = remember { LruCache<String, Bitmap>(12) }
    val visibleApps = remember(apps) { apps.distinctLaunchers() }
    LazyVerticalGrid(columns = GridCells.Adaptive(if (LocalAppearance.current.compactDock) 88.dp else 112.dp), modifier = modifier, contentPadding = PaddingValues(vertical = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        items(builtins, key = { it }) { entry ->
            val source = when (entry) {
                Builtin.ChromiumGpu -> Builtin.Chromium
                else -> entry
            }
            val png = builtinApps.firstOrNull { it.umlBuiltin == source }?.umlPng
            val bitmap by produceState<Bitmap?>(png?.let(builtinCache::get), png) {
                value = png?.let { key -> builtinCache.get(key) ?: withContext(Dispatchers.Default) {
                    decodeUmlIcon(key)?.also { builtinCache.put(key, it) }
                } }
            }
            AppTile(entry.title, terminalAvailable || entry !in listOf(Builtin.Bash, Builtin.OpenCode, Builtin.Vim, Builtin.Command), { builtin(entry) }) {
                val icon = bitmap
                if (icon == null) BuiltinIcon(entry)
                else Image(remember(icon) { icon.asImageBitmap() }, contentDescription = null, modifier = Modifier.size(56.dp))
            }
        }
        items(visibleApps, key = LinuxApp::id) { app ->
            val bitmap by produceState<Bitmap?>(cache.get(app), cache, app) {
                value = cache.get(app) ?: withContext(Dispatchers.IO) {
                    val icon = if (app.umlPng != null) decodeUmlIcon(app.umlPng) else icons.load(app, null, pixels)
                    icon?.also { cache.put(app, it) }
                }
            }
            AppTile(app.displayName, open = { open(app) }) {
                val icon = bitmap
                if (icon != null) Image(remember(icon) { icon.asImageBitmap() }, contentDescription = null, modifier = Modifier.size(56.dp))
                else Surface(Modifier.size(56.dp), MaterialTheme.shapes.large, color = MaterialTheme.colorScheme.primaryContainer) {
                    Box(contentAlignment = Alignment.Center) {
                        Text(app.name.take(1).uppercase(), Modifier.clearAndSetSemantics {}, style = MaterialTheme.typography.titleLarge)
                    }
                }
            }
        }
    }
}
