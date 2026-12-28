package dev.warpterminal.mobile

import org.junit.Assert.*
import org.junit.Test

class WineProfileTest {
    @Test fun officeDesktopIsPerProgramAndOptionalForOldContainers() {
        val profile = WineProfile.decode(WineProfile().encode().substringBeforeLast(','))
        assertTrue(profile.officeDesktop)
        val original = profile.copy(officeDesktop = false)
        assertEquals(original, WineProfile.decode(original.encode()))
        val folder = """C:\Program Files\Microsoft Office\root\Office16"""
        for ((exe, program) in mapOf("WINWORD" to "Word", "excel" to "Excel", "POWERPNT" to "PowerPoint")) {
            val path = "$folder\\$exe.EXE"
            assertEquals("/desktop=$program,1200x780", profile.desktopArgument(WineRunner.OFFICE, path))
            assertEquals("/desktop", original.desktopArgument(WineRunner.OFFICE, path))
            assertEquals("/desktop", profile.copy(display = WineDisplay.WAYLAND).desktopArgument(WineRunner.OFFICE, path))
            assertEquals("/desktop", profile.desktopArgument(WineRunner.WINLATOR, path))
        }
        assertEquals("/desktop=Word,1200x780", profile.desktopArgument(WineRunner.OFFICE,
            "c:/Program Files (x86)/Microsoft Office/Office15/winword.exe"))
        for (path in listOf(null, "D:\\Excel.exe", "$folder\\setup.exe", "$folder\\OUTLOOK.EXE", "C:\\windows\\winecfg.exe"))
            assertEquals("/desktop", profile.desktopArgument(WineRunner.OFFICE, path))
    }

    @Test fun officeUsesWineD3dVulkanOnlyWhenExplicitlySelected() {
        val profile = WineProfile(vulkan = true)
        assertEquals("renderer=vulkan", profile.officeD3dConfig)
        assertEquals("renderer=gl", WineProfile().officeD3dConfig)
        assertEquals("renderer=gl", profile.copy(display = WineDisplay.WAYLAND).officeD3dConfig)
        for (gl in WineGl.entries.filter { it != WineGl.DEFAULT }) {
            assertEquals("renderer=gl", profile.copy(gl = gl).officeD3dConfig)
        }
        assertFalse(profile.environment().containsKey("WINE_D3D_CONFIG"))
    }

    @Test fun allOptionsRoundTrip() {
        for (display in WineDisplay.entries) for (renderer in WineRenderer.entries) for (flags in 0..7) {
            val profile = WineProfile(display, renderer, flags and 1 != 0, flags and 2 != 0, flags and 4 != 0)
            assertEquals(profile, WineProfile.decode(profile.encode()))
        }
    }

    @Test fun invalidPreferencesUseCompatibleDefaults() {
        for (value in listOf(null, "", "X11,DXVK", "WAYLAND,BAD,true,false,true", "X11,DXVK,0,false,true")) {
            assertEquals(WineProfile(), WineProfile.decode(value))
        }
    }

    @Test fun oldContainersKeepSelectionsAndIgnoreUnknownExtensions() {
        val original = WineProfile(WineDisplay.WAYLAND, WineRenderer.VKD3D, false, true, false)
        val stored = "WAYLAND,VKD3D,false,true,false"
        assertEquals(original, WineProfile.decode(stored))
        assertEquals(original.copy(preset = WineBoxPreset.CONSERVATIVE, memory = WineMemory.M2048),
            WineProfile.decode("$stored,UNKNOWN,CONSERVATIVE,999,M2048,invalid"))
        assertFalse(original.environment().containsKey("DXVK_CONFIG"))
        assertFalse(original.environment().containsKey("DXVK_HUD"))
    }

    @Test fun extendedPreferencesRoundTrip() {
        for (scale in WineScale.entries) for (preset in WineBoxPreset.entries)
            for (limit in WineFrameLimit.entries) for (memory in WineMemory.entries) for (hud in WineHud.entries) {
                val profile = WineProfile(scale = scale, preset = preset, frameLimit = limit, memory = memory, hud = hud)
                assertEquals(profile, WineProfile.decode(profile.encode()))
            }
    }

    @Test fun box64PresetsDoNotOverrideHostWorkaround() {
        assertTrue(WineBoxPreset.DEFAULT.environment().isEmpty())
        assertNull(WineProfile().environment()["BOX64_RCFILE"])
        assertTrue(WineBoxPreset.serviceDefaults.contains("[services.exe]\nBOX64_DYNAREC_BIGBLOCK=2"))
        assertFalse(WineBoxPreset.serviceDefaults.contains("[mt-test.exe]"))
        for (preset in WineBoxPreset.entries.drop(1)) {
            assertEquals("/opt/mt-tools/mt-box64rc", WineProfile(preset = preset).environment()["BOX64_RCFILE"])
            val env = WineProfile(preset = preset).environment().filterKeys { it.startsWith("BOX64_DYNAREC_") }
            assertEquals(11, env.size)
            assertFalse(env.containsKey("BOX64_DYNAREC_NOHOSTEXT"))
            assertEquals(if (preset == WineBoxPreset.PERFORMANCE) "512" else "128", env["BOX64_DYNAREC_FORWARD"])
            assertEquals(if (preset == WineBoxPreset.STABILITY) "0" else "1", env["BOX64_DYNAREC_WAIT"])
        }
        assertEquals(listOf("0", "1", "2", "3"), WineBoxPreset.entries.drop(1).map { it.environment()["BOX64_DYNAREC_BIGBLOCK"] })
    }

    @Test fun dxvkOptionsFollowRendererAndPreserveDisplaySettings() {
        val profile = WineProfile(frameLimit = WineFrameLimit.FPS45, memory = WineMemory.M1024, hud = WineHud.DETAILS)
        assertFalse(profile.environment().keys.any { it.startsWith("DXVK_") })
        for (display in WineDisplay.entries) for (renderer in listOf(WineRenderer.DXVK, WineRenderer.VKD3D)) {
            val env = profile.copy(display = display, renderer = renderer).environment()
            val options = env.getValue("DXVK_CONFIG").split("; ")
            assertTrue(options.containsAll(listOf("dxgi.maxFrameRate = 45", "d3d9.maxFrameRate = 45",
                "dxgi.maxDeviceMemory = 1024", "dxgi.maxSharedMemory = 1024", "d3d9.maxAvailableMemory = 1024")))
            assertEquals(display == WineDisplay.X11, "dxgi.syncInterval = 0" in options)
            assertEquals(display == WineDisplay.X11, "d3d9.presentInterval = 0" in options)
            assertEquals("devinfo,fps,frametimes,memory", env["DXVK_HUD"])
        }
    }

    @Test fun driverVersionsArePerContainerAndIndependentOfDxvk() {
        val old = WineProfile.decode("X11,DXVK,true,false,true")
        assertEquals(WineTurnip.V2632, old.turnip)
        for (version in WineTurnip.entries) for (gl in WineGl.entries) {
            val profile = WineProfile(gl = gl, turnip = version, vulkan = true)
            assertEquals(profile, WineProfile.decode(profile.encode()))
            val env = profile.environment()
            assertTrue(profile.dlls.isEmpty())
            assertEquals("/opt/mt-tools/turnip-${version.version}.json", env["VK_DRIVER_FILES"])
            assertEquals(env["VK_DRIVER_FILES"], env["VK_ICD_FILENAMES"])
            assertEquals(gl == WineGl.ZINK, env["GALLIUM_DRIVER"] == "zink")
            assertEquals(gl == WineGl.SOFTPIPE, env["LIBGL_ALWAYS_SOFTWARE"] == "1")
            assertNull(profile.copy(display = WineDisplay.WAYLAND).environment()["GALLIUM_DRIVER"])
        }
    }

    @Test fun customDriversMountOnlyWhenSelected() {
        val profile = WineProfile(gl = WineGl.FREEDRENO, turnipBuild = "1".repeat(64), glBuild = "a".repeat(64))
        assertEquals(profile, WineProfile.decode(profile.encode()))
        val env = profile.environment()
        assertEquals("freedreno", env["GALLIUM_DRIVER"])
        assertNull(env["VK_DRIVER_FILES"])
        assertTrue(env.getValue("LD_LIBRARY_PATH").startsWith("/opt/mt-gl:"))
        assertEquals("/opt/mt-turnip/turnip.json", profile.copy(gl = WineGl.ZINK).environment()["VK_DRIVER_FILES"])
        assertEquals("", WineProfile.decode(profile.copy(glBuild = "../bad").encode()).glBuild)
    }

    @Test fun runnerArchivesHaveDistinctAndPinnedLayouts() {
        val runners = WineRunner.entries.filter { it.asset != null }
        assertEquals(4, runners.size)
        assertEquals(4, runners.map { it.directory }.distinct().size)
        for (version in runners) {
            assertTrue(version.asset!!.path.contains("/releases/download/"))
            assertTrue(version.asset.bytes > 0)
            assertEquals(version == WineRunner.GE_1120 || version == WineRunner.CACHY_1204,
                version.directory.endsWith("/files"))
        }
    }

    @Test fun driversAreMutuallyExclusive() {
        val x11 = WineProfile().environment()
        val wayland = WineProfile(WineDisplay.WAYLAND).environment()
        assertEquals(":0", x11["DISPLAY"])
        assertNull(x11["WAYLAND_DISPLAY"])
        assertTrue(x11.getValue("WINEDLLOVERRIDES").contains("winewayland.drv="))
        assertEquals("wayland-0", wayland["WAYLAND_DISPLAY"])
        assertNull(wayland["DISPLAY"])
        assertTrue(wayland.getValue("WINEDLLOVERRIDES").contains("winex11.drv="))
    }

    @Test fun graphicsSoundAndInputAreIndependent() {
        val basic = WineProfile()
        val dxvk = basic.copy(renderer = WineRenderer.DXVK, sound = false)
        val full = basic.copy(renderer = WineRenderer.VKD3D, gamepad = true)
        assertTrue(basic.dlls.isEmpty())
        assertNull(basic.environment()["VK_DRIVER_FILES"])
        assertFalse(basic.environment().getValue("WINEDLLOVERRIDES").contains("winealsa.drv="))
        assertTrue(dxvk.environment().getValue("WINEDLLOVERRIDES").contains("winealsa.drv="))
        assertNotNull(dxvk.environment()["VK_DRIVER_FILES"])
        assertTrue("d3d11" in dxvk.dlls && "d3d12" !in dxvk.dlls && "xinput1_3" !in dxvk.dlls)
        assertTrue(full.dlls.containsAll(dxvk.dlls + WineProfile.pads + listOf("d3d12", "d3d12core")))
    }
}
