package dev.warpterminal.mobile

import android.graphics.Bitmap
import android.util.LruCache
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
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
    val color = LocalContentColor.current
    Canvas(Modifier.size(24.dp).semantics { if (description != null) contentDescription = description }) {
        val u = size.width / 24
        fun line(x: Int, y: Int, endX: Int, endY: Int) = drawLine(color, Offset(x*u, y*u), Offset(endX*u, endY*u), 2*u, StrokeCap.Round)
        when (symbol) {
            Symbol.Settings -> {
                drawCircle(color, 7.5f*u, style = Stroke(2*u))
                drawCircle(color, 2.8f*u, style = Stroke(2*u))
                repeat(8) { rotate(it * 45f) { drawLine(color, Offset(12*u, 2*u), Offset(12*u, 4*u), 3*u, StrokeCap.Round) } }
            }
            Symbol.Add -> { line(4,12,20,12); line(12,4,12,20) }
            Symbol.Clear -> { line(6,6,18,18); line(6,18,18,6) }
            Symbol.Search -> { drawCircle(color, 7*u, Offset(10*u, 10*u), style = Stroke(2*u)); line(15,15,21,21) }
            Symbol.More -> repeat(3) { drawCircle(color, 1.9f*u, Offset((5+7*it)*u,12*u)) }
            Symbol.Back -> { line(4,12,20,12); line(4,12,11,5); line(4,12,11,19) }
        }
    }
}

internal enum class Builtin(val title: String, val monogram: String, val tint: Color) {
    Bash("Bash", ">_", Color(0xFF70E2BD)),
    OpenCode("OpenCode 终端版", "OC", Color(0xFFC3B9FE)),
    Vim("Vim", "V", Color(0xFF8BD588)),
    Command("自定义命令", "{ }", Color(0xFFFFC37B)),
    Mousepad("Mousepad", "M", Color(0xFF89DCD4)),
    Xeyes("xeyes", "X", Color(0xFFF3CCE7)),
    Chromium("Chromium", "Cr", Color(0xFF8BD588)),
    Electron("Electron", "E", Color(0xFF9FD5FF)),
    ChromiumGpu("Chromium GPU", "Cr", Color(0xFF85D9C2)),
    ElectronGpu("Electron GPU", "E", Color(0xFF85D9C2)),
    Virgl("VirGL 加速", "3D", Color(0xFF85D9C2)),
    Gles("Adreno GLES", "GL", Color(0xFFF4C786)),
    Docker("Docker", "D", Color(0xFF78A9FF)),
}

@Composable
private fun BuiltinIcon(entry: Builtin) {
    val tint = entry.tint
    Box(Modifier.size(56.dp).background(Brush.linearGradient(listOf(tint, tint.copy(alpha = .72f))),
        RoundedCornerShape(16.dp)).border(1.dp, Color.White.copy(alpha = .32f), RoundedCornerShape(16.dp)),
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
    val entries = builtins.filter { it.title.contains(filter, ignoreCase = true) }
    val matching = remember(apps, filter) { apps.orEmpty().filter {
        it.umlBuiltin == null && it.displayName.contains(filter, ignoreCase = true)
    } }
    Column(modifier.padding(horizontal = 12.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        GlassPanel(Modifier.padding(vertical = 8.dp).widthIn(max = 430.dp).fillMaxWidth(), CircleShape) {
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
            open, entries, terminalAvailable, builtin, apps.orEmpty().filter { it.umlBuiltin != null })
    }
}

@Composable
internal fun LinuxAppGrid(apps: List<LinuxApp>, icons: ShortcutIcon, modifier: Modifier,
    open: (LinuxApp) -> Unit, builtins: List<Builtin> = emptyList(), terminalAvailable: Boolean = true,
    builtin: (Builtin) -> Unit = {}, builtinApps: List<LinuxApp> = emptyList()) {
    val pixels = with(LocalDensity.current) { 56.dp.roundToPx().coerceAtMost(256) }
    val cache = remember(icons, pixels) { LruCache<LinuxApp, Bitmap>(64) }
    val visibleApps = remember(apps) { apps.distinctLaunchers() }
    LazyVerticalGrid(columns = GridCells.Adaptive(96.dp), modifier = modifier, contentPadding = PaddingValues(vertical = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        items(builtins, key = { it }) { entry ->
            val source = when (entry) {
                Builtin.ChromiumGpu -> Builtin.Chromium
                else -> entry
            }
            val png = builtinApps.firstOrNull { it.umlBuiltin == source }?.umlPng
            val bitmap by produceState<Bitmap?>(null, png) {
                value = png?.let { withContext(Dispatchers.Default) { decodeUmlIcon(it) } }
            }
            AppTile(entry.title, terminalAvailable, { builtin(entry) }) {
                val icon = bitmap
                if (icon == null) BuiltinIcon(entry)
                else Image(icon.asImageBitmap(), contentDescription = null, modifier = Modifier.size(56.dp))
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
                if (icon != null) Image(icon.asImageBitmap(), contentDescription = null, modifier = Modifier.size(56.dp))
                else GlassPanel(Modifier.size(56.dp), RoundedCornerShape(16.dp)) {
                    Box(contentAlignment = Alignment.Center) {
                        Text(app.name.take(1).uppercase(), Modifier.clearAndSetSemantics {}, style = MaterialTheme.typography.titleLarge)
                    }
                }
            }
        }
    }
}
