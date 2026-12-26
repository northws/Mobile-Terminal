package dev.warpterminal.mobile

internal enum class Palette(val label: String) {
    Sky("浅色"), Ocean("深色"),
}

internal enum class TerminalSize(val label: String, val blockSp: Int, val gridSp: Int) {
    Compact("小", 11, 12), Standard("标准", 13, 14), Large("大", 16, 17),
}

internal data class Appearance(
    val palette: Palette = Palette.Sky,
    val size: TerminalSize = TerminalSize.Standard,
    val compactDock: Boolean = false,
    val shortcutKeys: Boolean = true,
    val automaticIme: Boolean = false,
    val clipboardSync: Boolean = true,
    val touchpad: Boolean = false,
) {
    companion object {
        fun restore(palette: String?, size: String?, compactDock: Boolean = false,
            shortcutKeys: Boolean = true, automaticIme: Boolean = false,
            clipboardSync: Boolean = true, touchpad: Boolean = false) = Appearance(
            if (palette == "Ocean" || palette == "Mint") Palette.Ocean else Palette.Sky,
            TerminalSize.entries.find { it.name == size } ?: TerminalSize.Standard,
            compactDock, shortcutKeys, automaticIme, clipboardSync, touchpad,
        )
    }
}

internal fun fullscreenOwner(owner: Int?, selected: Int?): Int? = owner?.takeIf { it == selected }
