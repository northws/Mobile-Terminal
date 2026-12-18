package dev.warpterminal.mobile

/** Advisory, refreshed by the current guest. Never used as launch arguments. */
internal enum class DesktopRendering { DEFAULT, SOFTWARE, BLOCKED;
    companion object {
        fun parse(wire: String) = when (wire) {
            "software" -> SOFTWARE
            "blocked" -> BLOCKED
            else -> DEFAULT
        }
    }
}

/** Only these wire values can be included in a launch marker. */
internal enum class DockRendering(val wire: String, val label: String, val needsIcd: Boolean = false) {
    DEFAULT("", "默认"),
    VIRGL("virgl", "VirGL"),
    ZINK("zink", "Zink · 系统 Vulkan", true),
    ZINK_TURNIP("zink-turnip", "Zink · Turnip", true),
    VULKAN("vulkan", "ANGLE · 系统 Vulkan", true),
    TURNIP("turnip", "ANGLE · Turnip", true),
    SOFTWARE("software", "软件渲染");

    fun available(wayland: Boolean, icd: Boolean) = this == DEFAULT || (wayland && (!needsIcd || icd))
}

internal val UmlAction.dockModes: List<DockRendering> get() = when (this) {
    UmlAction.CHROMIUM, UmlAction.CHROMIUMGPU -> listOf(DockRendering.DEFAULT, DockRendering.VIRGL,
        DockRendering.VULKAN, DockRendering.TURNIP, DockRendering.SOFTWARE)
    UmlAction.MOUSEPAD, UmlAction.DESKTOP -> listOf(DockRendering.DEFAULT, DockRendering.VIRGL,
        DockRendering.ZINK, DockRendering.ZINK_TURNIP, DockRendering.SOFTWARE)
    else -> emptyList()
}

internal fun UmlAction.dockId(desktopKey: String?): String = when (this) {
    UmlAction.DESKTOP -> requireNotNull(desktopKey).also { require(umlDesktopKey.matches(it)) }
    else -> request
}

internal fun UmlAction.launchMarker(desktopKey: String?, mode: DockRendering): String {
    val id = dockId(desktopKey)
    if (mode == DockRendering.DEFAULT) return if (this == UmlAction.DESKTOP) "req-app-$id" else "req-$id"
    require(mode in dockModes)
    return "req-app-$id-${mode.wire}"
}
