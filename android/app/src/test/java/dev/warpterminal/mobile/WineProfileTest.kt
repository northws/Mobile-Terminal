package dev.warpterminal.mobile

import org.junit.Assert.*
import org.junit.Test

class WineProfileTest {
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
