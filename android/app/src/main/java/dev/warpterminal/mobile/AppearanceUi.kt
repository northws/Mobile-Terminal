package dev.warpterminal.mobile

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.selection.toggleable
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

internal val LocalAppearance = staticCompositionLocalOf { Appearance() }
internal val LocalTerminalSize = staticCompositionLocalOf { TerminalSize.Standard }

@Composable
internal fun gridFontPixels(): Int {
    val size = LocalTerminalSize.current.gridSp.sp
    return with(LocalDensity.current) { size.roundToPx() }
}

// Use a deeper tone of sky blue for text and filled controls on white.
private val sky = lightColorScheme(
    primary = Color(0xFF0075AC), onPrimary = Color.White,
    primaryContainer = Color(0xFFBFE9FF), onPrimaryContainer = Color(0xFF00344F),
    secondary = Color(0xFF426477), onSecondary = Color.White,
    secondaryContainer = Color(0xFFD8F0FF), onSecondaryContainer = Color(0xFF004D72),
    tertiary = Color(0xFF006B68), tertiaryContainer = Color(0xFFA1F0E9), onTertiaryContainer = Color(0xFF003735),
    background = Color.White, onBackground = Color(0xFF171D21),
    surface = Color.White, onSurface = Color(0xFF171D21),
    surfaceVariant = Color(0xFFDFE7ED), onSurfaceVariant = Color(0xFF424C54),
    surfaceContainerLowest = Color.White, surfaceContainerLow = Color(0xFFF5F8FB),
    surfaceContainer = Color(0xFFEFF4F8), surfaceContainerHigh = Color(0xFFE9EFF4),
    surfaceContainerHighest = Color(0xFFE1E9EE), surfaceTint = Color(0xFF0075AC),
    outline = Color(0xFF707A82), outlineVariant = Color(0xFFC1CBD2), inversePrimary = Color(0xFF7CD1FF),
)
private val ocean = darkColorScheme(
    primary = Color(0xFF80D0FF), onPrimary = Color(0xFF003450),
    primaryContainer = Color(0xFF004D72), onPrimaryContainer = Color(0xFFC7E7FF),
    secondary = Color(0xFFADCBDC), onSecondary = Color(0xFF183342),
    secondaryContainer = Color(0xFF244556), onSecondaryContainer = Color(0xFFD3EDFF),
    tertiaryContainer = Color(0xFF00504D), onTertiaryContainer = Color(0xFFA1F0E9),
    background = Color(0xFF101417), onBackground = Color(0xFFE0E3E7),
    surface = Color(0xFF101417), onSurface = Color(0xFFE0E3E7),
    surfaceVariant = Color(0xFF404950), onSurfaceVariant = Color(0xFFBFC8CF),
    surfaceContainerLowest = Color(0xFF0B0F12), surfaceContainerLow = Color(0xFF181D21),
    surfaceContainer = Color(0xFF1C2126), surfaceContainerHigh = Color(0xFF262C31),
    surfaceContainerHighest = Color(0xFF31373C), surfaceTint = Color(0xFF80D0FF),
    outline = Color(0xFF8A939A), outlineVariant = Color(0xFF404950), inversePrimary = Color(0xFF0075AC),
)
internal val Palette.colors get() = if (this == Palette.Sky) sky else ocean

@Composable
internal fun SwitchSetting(title: String, checked: Boolean, enabled: Boolean = true, detail: String? = null,
    change: (Boolean) -> Unit) {
    ListItem(
        headlineContent = { Text(title) },
        supportingContent = detail?.let { { Text(it) } },
        trailingContent = { Switch(checked = checked, enabled = enabled, onCheckedChange = null) },
        modifier = Modifier.fillMaxWidth().toggleable(checked, enabled, Role.Switch, change),
        colors = ListItemDefaults.colors(headlineColor = MaterialTheme.colorScheme.onSurface.copy(alpha = if (enabled) 1f else .38f)),
    )
}

@Composable
internal fun <T> ChoiceBar(values: List<T>, selected: T, label: (T) -> String, enabled: Boolean = true,
    change: (T) -> Unit) {
    SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth().padding(horizontal = 16.dp)) {
        values.forEachIndexed { index, item ->
            SegmentedButton(selected = item == selected, onClick = { change(item) }, enabled = enabled,
                shape = SegmentedButtonDefaults.itemShape(index, values.size)) { Text(label(item)) }
        }
    }
}

@Composable
internal fun AppearanceControls(value: Appearance, change: (Appearance) -> Unit) {
    SectionTitle("主题")
    ChoiceBar(Palette.entries, value.palette, Palette::label) { change(value.copy(palette = it)) }
    SwitchSetting("紧凑程序坞", value.compactDock) { change(value.copy(compactDock = it)) }
    HorizontalDivider(Modifier.padding(horizontal = 16.dp))
    SectionTitle("终端字号")
    ChoiceBar(TerminalSize.entries, value.size, TerminalSize::label) { change(value.copy(size = it)) }
    Card(Modifier.padding(16.dp).fillMaxWidth(),
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainerLow)) {
        Text("$ echo 你好\n你好", Modifier.padding(16.dp), fontFamily = FontFamily.Monospace,
            fontSize = value.size.blockSp.sp, color = MaterialTheme.colorScheme.onSurface)
    }
    SwitchSetting("显示终端快捷键", value.shortcutKeys) { change(value.copy(shortcutKeys = it)) }
    SwitchSetting("图形应用自动弹出键盘", value.automaticIme) { change(value.copy(automaticIme = it)) }
    SwitchSetting("与 Linux 同步文本剪贴板", value.clipboardSync) { change(value.copy(clipboardSync = it)) }
    Text("仅前台图形窗口可读写 Android 剪贴板。前台终端可通过 OSC 52 复制文本。",
        Modifier.padding(horizontal = 16.dp), style = MaterialTheme.typography.bodySmall)
    SwitchSetting("触控板模式", value.touchpad) { change(value.copy(touchpad = it)) }
    Text("在图形窗口单指移动指针，轻点左键，双击按住拖动，双指滚动或轻点右键。外接键盘直传按键。",
        Modifier.padding(horizontal = 16.dp), style = MaterialTheme.typography.bodySmall)
    TextButton(modifier = Modifier.padding(horizontal = 8.dp), onClick = { change(Appearance()) }) { Text("恢复默认外观") }
}
