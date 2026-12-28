package dev.warpterminal.mobile

internal enum class WineDisplay(val label: String) { X11("XWayland"), WAYLAND("原生 Wayland") }
internal enum class WineRenderer(val label: String) {
    BUILTIN("Wine 默认"), DXVK("DXVK"), VKD3D("DXVK + VKD3D")
}
internal enum class WineGl(val label: String) {
    DEFAULT("默认"), SOFTPIPE("Mesa softpipe · 软件"), ZINK("Zink · OpenGL 转 Turnip"),
    FREEDRENO("Freedreno · 原生 DRM（实验）")
}
internal enum class WineTurnip(val version: String) { V2632("26.3.2"), V2633("26.3.3") }
internal enum class WineScale(val factor: Float) {
    SYSTEM(0f), P100(1f), P125(1.25f), P150(1.5f), P175(1.75f), P200(2f), P250(2.5f), P300(3f);
    val label get() = if (this == SYSTEM) "跟随系统" else "${(factor * 100).toInt()}%"
}
internal enum class WineFrameLimit(val fps: Int) {
    OFF(0), FPS30(30), FPS45(45), FPS60(60), FPS90(90), FPS120(120);
    val label get() = if (this == OFF) "不限" else "$fps FPS"
}
internal enum class WineMemory(val mib: Int) {
    AUTO(0), M512(512), M1024(1024), M2048(2048), M4096(4096);
    val label get() = if (this == AUTO) "自动" else "$mib MiB"
}
internal enum class WineHud(val label: String, val config: String?) {
    OFF("关闭", null), FPS("帧率", "fps"), DETAILS("详细统计", "devinfo,fps,frametimes,memory")
}

// Match Winlator's Box64PresetManager for the pinned Box64 0.4.4 build.
internal enum class WineBoxPreset(val label: String) {
    DEFAULT("Box64 默认"), STABILITY("稳定"), CONSERVATIVE("兼容"), INTERMEDIATE("均衡"), PERFORMANCE("性能");

    fun environment(): Map<String, String> {
        if (this == DEFAULT) return emptyMap()
        val fast = this == PERFORMANCE
        val stable = this == STABILITY
        val balanced = this == INTERMEDIATE
        val conservative = this == CONSERVATIVE
        fun bit(flag: Boolean) = if (flag) "1" else "0"
        return mapOf(
            "SAFEFLAGS" to if (fast) "1" else "2",
            "FASTNAN" to bit(fast || balanced), "FASTROUND" to bit(fast), "X87DOUBLE" to bit(!fast),
            "BIGBLOCK" to when { stable -> "0"; conservative -> "1"; balanced -> "2"; else -> "3" },
            "STRONGMEM" to when { stable -> "2"; conservative -> "1"; else -> "0" },
            "FORWARD" to if (fast) "512" else "128", "CALLRET" to bit(fast),
            "WAIT" to bit(!stable), "NATIVEFLAGS" to bit(fast),
            "WEAKBARRIER" to when { stable -> "0"; conservative -> "1"; else -> "2" },
        ).mapKeys { "BOX64_DYNAREC_${it.key}" }
    }

    companion object {
        // Keep Wine's shared services on Box64 0.4.4 defaults. Applying a game's
        // preset during wineboot can block services.exe while starting winedevice.
        val serviceDefaults = buildString {
            val defaults = mapOf("BIGBLOCK" to 2, "FASTNAN" to 1, "FASTROUND" to 1, "FORWARD" to 128,
                "NATIVEFLAGS" to 1, "SAFEFLAGS" to 1, "STRONGMEM" to 0, "WAIT" to 1, "WEAKBARRIER" to 1,
                "X87DOUBLE" to 0, "CALLRET" to 2)
            for (exe in listOf("wineserver", "wineboot.exe", "services.exe", "winedevice.exe", "plugplay.exe",
                "svchost.exe", "rpcss.exe", "explorer.exe", "winemenubuilder.exe")) {
                appendLine("[$exe]")
                for ((key, value) in defaults) appendLine("BOX64_DYNAREC_$key=$value")
            }
        }
    }
}

internal data class WineProfile(
    val display: WineDisplay = WineDisplay.X11,
    val renderer: WineRenderer = WineRenderer.BUILTIN,
    val sound: Boolean = true,
    val gamepad: Boolean = false,
    val chinese: Boolean = true,
    val scale: WineScale = WineScale.SYSTEM,
    val preset: WineBoxPreset = WineBoxPreset.DEFAULT,
    val frameLimit: WineFrameLimit = WineFrameLimit.OFF,
    val memory: WineMemory = WineMemory.AUTO,
    val hud: WineHud = WineHud.OFF,
    val gl: WineGl = WineGl.DEFAULT,
    val turnip: WineTurnip = WineTurnip.V2632,
    val vulkan: Boolean = false,
    val turnipBuild: String = "",
    val glBuild: String = "",
    val officeDesktop: Boolean = true,
) {
    val gpu get() = renderer != WineRenderer.BUILTIN
    val usesTurnip get() = gpu || vulkan || gl == WineGl.ZINK
    // The explicit Turnip switch opts Office into WineD3D Vulkan. Preserve the
    // selected OpenGL backend and leave DXVK, VKD3D and offline setup alone.
    val officeD3dConfig get() = if (vulkan && gl == WineGl.DEFAULT && display == WineDisplay.X11)
        "renderer=vulkan" else "renderer=gl"
    // Keep Office's transient setup and sign-in windows on the same X surface
    // as their parent. Each program gets its own desktop within this prefix.
    fun desktopArgument(runner: WineRunner, executable: String?): String {
        if (!officeDesktop || display != WineDisplay.X11 || runner != WineRunner.OFFICE || executable == null)
            return "/desktop"
        val path = executable.replace('\\', '/')
        if (!officeDirectory.matches(path.substringBeforeLast('/', ""))) return "/desktop"
        val name = when (path.substringAfterLast('/').uppercase()) {
            "WINWORD.EXE" -> "Word"
            "EXCEL.EXE" -> "Excel"
            "POWERPNT.EXE" -> "PowerPoint"
            else -> return "/desktop"
        }
        return "/desktop=$name,1200x780"
    }

    val dlls get() = buildList {
        if (gpu) addAll(listOf("d3d8", "d3d9", "d3d10core", "d3d11", "dxgi"))
        if (renderer == WineRenderer.VKD3D) addAll(listOf("d3d12", "d3d12core"))
        if (gamepad) addAll(pads)
    }
    fun encode() = listOf(display.name, renderer.name, sound, gamepad, chinese,
        scale.name, preset.name, frameLimit.name, memory.name, hud.name, gl.name, turnip.name, vulkan, turnipBuild, glBuild, officeDesktop).joinToString(",")

    fun environment(nativeDlls: List<String> = emptyList()) = buildMap {
        putAll(preset.environment())
        if (preset != WineBoxPreset.DEFAULT) put("BOX64_RCFILE", "/opt/mt-tools/mt-box64rc")
        val overrides = mutableListOf("winemenubuilder.exe=", "winepulse.drv=")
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
        if (gl != WineGl.DEFAULT && display == WineDisplay.X11) {
            val lib = if (glBuild.isEmpty()) "/opt/mt-tools/office" else WineDriver.GL.mount
            put("LD_LIBRARY_PATH", "$lib:/opt/mt-tools/lib:/usr/lib")
            put("GALLIUM_DRIVER", gl.name.lowercase())
            if (gl == WineGl.SOFTPIPE) put("LIBGL_ALWAYS_SOFTWARE", "1")
            put("XLIB_NO_SHM", "1")
            put("XLIB_SKIP_ARGB_VISUALS", "1")
        }
        if (usesTurnip) {
            val manifest = if (turnipBuild.isEmpty()) "/opt/mt-tools/turnip-${turnip.version}.json"
                else "${WineDriver.TURNIP.mount}/turnip.json"
            put("VK_ICD_FILENAMES", manifest)
            put("VK_DRIVER_FILES", manifest)
            // TAWC exposes shm surfaces, not a DRM render node. Keep GPU rendering
            // and copy the final image through the CPU-visible WSI buffer.
            put("MESA_VK_WSI_DEBUG", "sw,noshm,buffer")
            if (display == WineDisplay.X11) put("MESA_VK_WSI_PRESENT_MODE", "immediate")
        }
        if (gpu) {
            val dxvk = buildList {
                if (display == WineDisplay.X11) {
                    add("dxgi.syncInterval = 0")
                    add("d3d9.presentInterval = 0")
                }
                if (frameLimit != WineFrameLimit.OFF) {
                    add("dxgi.maxFrameRate = ${frameLimit.fps}")
                    add("d3d9.maxFrameRate = ${frameLimit.fps}")
                }
                if (memory != WineMemory.AUTO) {
                    add("dxgi.maxDeviceMemory = ${memory.mib}")
                    add("dxgi.maxSharedMemory = ${memory.mib}")
                    add("d3d9.maxAvailableMemory = ${memory.mib}")
                }
            }
            if (dxvk.isNotEmpty()) put("DXVK_CONFIG", dxvk.joinToString("; "))
            hud.config?.let { put("DXVK_HUD", it) }
            put("DXVK_LOG_LEVEL", "none")
            put("VKD3D_DEBUG", "none")
            put("XDG_CACHE_HOME", "/home/xuser/.cache")
        }
        if (nativeDlls.isNotEmpty()) overrides.add(nativeDlls.joinToString(",") + "=n,b")
        if (dlls.isNotEmpty()) overrides.add(dlls.joinToString(",") + "=n")
        put("WINEDLLOVERRIDES", overrides.joinToString(";"))
        put("ANDROID_ALSA_SERVER", "/tmp/a")
        put("ANDROID_ASERVER_USE_SHM", "false")
        put("ALSA_CONFIG_PATH", "/etc/alsa/conf.d/android_aserver.conf")
        put("ALSA_PLUGIN_DIR", "/usr/lib/alsa-lib")
    }

    companion object {
        private val officeDirectory = Regex(
            """C:/Program Files( \(x86\))?/Microsoft Office/(root/Office16|Office1[456])""", RegexOption.IGNORE_CASE)
        val pads = listOf("xinput1_1", "xinput1_2", "xinput1_3", "xinput1_4", "xinput9_1_0")
        fun decode(value: String?): WineProfile = runCatching {
            val parts = requireNotNull(value).split(',')
            // The original five fields are required. New preferences are optional and independent.
            fun <T : Enum<T>> option(index: Int, values: List<T>, fallback: T) =
                values.firstOrNull { it.name == parts.getOrNull(index) } ?: fallback
            fun build(index: Int) = parts.getOrNull(index)?.takeIf { it.matches(Regex("[a-f0-9]{64}")) }.orEmpty()
            WineProfile(WineDisplay.valueOf(parts[0]), WineRenderer.valueOf(parts[1]),
                parts[2].toBooleanStrict(), parts[3].toBooleanStrict(), parts[4].toBooleanStrict(),
                option(5, WineScale.entries, WineScale.SYSTEM),
                option(6, WineBoxPreset.entries, WineBoxPreset.DEFAULT),
                option(7, WineFrameLimit.entries, WineFrameLimit.OFF),
                option(8, WineMemory.entries, WineMemory.AUTO),
                option(9, WineHud.entries, WineHud.OFF),
                option(10, WineGl.entries, WineGl.DEFAULT),
                option(11, WineTurnip.entries, WineTurnip.V2632),
                parts.getOrNull(12)?.toBooleanStrictOrNull() ?: false, build(13), build(14),
                parts.getOrNull(15)?.toBooleanStrictOrNull() ?: true)
        }.getOrElse { WineProfile() }
    }
}
