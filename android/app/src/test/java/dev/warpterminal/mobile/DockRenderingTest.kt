package dev.warpterminal.mobile

import org.junit.Assert.*
import org.junit.Test

class DockRenderingTest {
    private val id = "a".repeat(64)

    @Test fun defaultUsesLegacyRequestsAndExplicitModesStayWithTheirLauncher() {
        assertEquals("req-app-$id", UmlAction.DESKTOP.launchMarker(id, DockRendering.DEFAULT))
        assertEquals("req-chromium-gpu", UmlAction.CHROMIUMGPU.launchMarker(null, DockRendering.DEFAULT))
        assertEquals("req-app-$id-zink-turnip", UmlAction.DESKTOP.launchMarker(id, DockRendering.ZINK_TURNIP))
        assertEquals("req-app-mousepad-software", UmlAction.MOUSEPAD.launchMarker(null, DockRendering.SOFTWARE))
        assertEquals("req-app-chromium-gpu-turnip", UmlAction.CHROMIUMGPU.launchMarker(null, DockRendering.TURNIP))
        assertEquals("req-app-chromium-virgl", UmlAction.CHROMIUM.launchMarker(null, DockRendering.VIRGL))
        assertEquals("req-shutdown", UmlAction.SHUTDOWN.launchMarker(null, DockRendering.DEFAULT))
    }

    @Test fun malformedKeysAndModesForOtherLaunchersAreRejected() {
        for (invalid in listOf(null, "", "mousepad", "../$id", "$id-turnip", id.uppercase())) {
            assertThrows(IllegalArgumentException::class.java) { UmlAction.DESKTOP.launchMarker(invalid, DockRendering.VIRGL) }
        }
        for (action in UmlAction.entries) for (mode in DockRendering.entries) {
            if (mode == DockRendering.DEFAULT || mode in action.dockModes) continue
            assertThrows(IllegalArgumentException::class.java) { action.launchMarker(id, mode) }
        }
    }

    @Test fun respectsSessionSettings() {
        for (mode in DockRendering.entries) {
            assertTrue(mode.available(wayland = true, icd = true))
            assertEquals(mode == DockRendering.DEFAULT, mode.available(wayland = false, icd = true))
            assertEquals(mode in listOf(DockRendering.DEFAULT, DockRendering.VIRGL, DockRendering.SOFTWARE),
                mode.available(wayland = true, icd = false))
        }
    }
}
