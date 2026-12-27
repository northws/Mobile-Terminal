package dev.warpterminal.mobile

internal enum class WineDisplay(val label: String) { X11("XWayland"), WAYLAND("原生 Wayland") }
internal enum class WineRenderer(val label: String) {
    BUILTIN("Wine 默认"), DXVK("DXVK"), VKD3D("DXVK + VKD3D")
}

internal data class WineProfile(
    val display: WineDisplay = WineDisplay.X11,
    val renderer: WineRenderer = WineRenderer.BUILTIN,
    val sound: Boolean = true,
    val gamepad: Boolean = false,
    val chinese: Boolean = true,
) {
    val gpu get() = renderer != WineRenderer.BUILTIN
    val dlls get() = buildList {
        if (gpu) addAll(listOf("d3d8", "d3d9", "d3d10core", "d3d11", "dxgi"))
        if (renderer == WineRenderer.VKD3D) addAll(listOf("d3d12", "d3d12core"))
        if (gamepad) addAll(pads)
    }
    fun encode() = listOf(display.name, renderer.name, sound, gamepad, chinese).joinToString(",")

    fun environment() = buildMap {
        val overrides = mutableListOf("mscoree,mshtml,winemenubuilder.exe=", "winepulse.drv=")
        if (!sound) overrides.add("winealsa.drv=")
        if (display == WineDisplay.WAYLAND) {
            put("XDG_RUNTIME_DIR", "/usr/share/warp-display")
            put("WAYLAND_DISPLAY", "wayland-0")
            put("XDG_SESSION_TYPE", "wayland")
            put("XKB_CONFIG_ROOT", "/usr/share/X11/xkb")
            overrides.add("winex11.drv=")
        } else {
            put("DISPLAY", ":0")
            overrides.add("winewayland.drv=")
        }
        if (gpu) {
            put("VK_ICD_FILENAMES", "/opt/mt-gpu/turnip.json")
            put("VK_DRIVER_FILES", "/opt/mt-gpu/turnip.json")
            // TAWC exposes shm surfaces, not a DRM render node. Keep GPU rendering
            // and copy the final image through the CPU-visible WSI buffer.
            put("MESA_VK_WSI_DEBUG", "sw,noshm,buffer")
            if (display == WineDisplay.X11) {
                put("MESA_VK_WSI_PRESENT_MODE", "immediate")
                put("DXVK_CONFIG", "dxgi.syncInterval = 0; d3d9.presentInterval = 0")
            }
            put("DXVK_LOG_LEVEL", "none")
            put("VKD3D_DEBUG", "none")
            put("XDG_CACHE_HOME", "/home/xuser/.cache")
        }
        if (dlls.isNotEmpty()) overrides.add(dlls.joinToString(",") + "=n")
        put("WINEDLLOVERRIDES", overrides.joinToString(";"))
        put("ANDROID_ALSA_SERVER", "/tmp/a")
        put("ANDROID_ASERVER_USE_SHM", "false")
        put("ALSA_CONFIG_PATH", "/etc/alsa/conf.d/android_aserver.conf")
        put("ALSA_PLUGIN_DIR", "/usr/lib/alsa-lib")
    }

    companion object {
        val pads = listOf("xinput1_1", "xinput1_2", "xinput1_3", "xinput1_4", "xinput9_1_0")
        fun decode(value: String?): WineProfile = runCatching {
            val parts = requireNotNull(value).split(',')
            require(parts.size == 5)
            WineProfile(WineDisplay.valueOf(parts[0]), WineRenderer.valueOf(parts[1]),
                parts[2].toBooleanStrict(), parts[3].toBooleanStrict(), parts[4].toBooleanStrict())
        }.getOrElse { WineProfile() }
    }
}
