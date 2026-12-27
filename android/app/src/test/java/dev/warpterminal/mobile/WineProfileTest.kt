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
