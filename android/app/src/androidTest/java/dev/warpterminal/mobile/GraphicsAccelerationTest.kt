package dev.warpterminal.mobile

import android.content.ContextWrapper
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class GraphicsAccelerationTest {
    @Test fun dockChoicesSurviveRestartAndStayLocalToTheApplicationAndBackend() {
        val target = InstrumentationRegistry.getInstrumentation().targetContext
        val file = "test-dock-rendering"
        val context = object : ContextWrapper(target) {
            override fun getSharedPreferences(name: String, mode: Int) = target.getSharedPreferences(file, mode)
        }
        val id = "b".repeat(64)
        val tawc = LinuxApp(id, "Editor", "/usr/share/applications/editor.desktop")
        target.deleteSharedPreferences(file)
        try {
            val prefs = LaunchPreferences(context)
            prefs.setDockMode(UmlAction.DESKTOP, id, DockRendering.ZINK_TURNIP)
            prefs.setDockMode(UmlAction.CHROMIUMGPU, null, DockRendering.SOFTWARE)
            val restored = LaunchPreferences(context)
            assertEquals(DockRendering.ZINK_TURNIP, restored.dockMode(UmlAction.DESKTOP, id))
            assertEquals(DockRendering.SOFTWARE, restored.dockMode(UmlAction.CHROMIUMGPU, null))
            assertEquals(DockRendering.DEFAULT, restored.dockMode(UmlAction.CHROMIUM, null))
            assertEquals(DockRendering.DEFAULT, restored.dockMode(UmlAction.DESKTOP, "c".repeat(64)))
            assertEquals(ChromiumRendering.AUTOMATIC, restored.tawcMode(tawc))
            restored.setTawcMode(tawc, ChromiumRendering.SOFTWARE)
            restored.setDockMode(UmlAction.DESKTOP, id, DockRendering.DEFAULT)
            assertEquals(DockRendering.DEFAULT, prefs.dockMode(UmlAction.DESKTOP, id))
            assertEquals(ChromiumRendering.SOFTWARE, prefs.tawcMode(tawc.copy(name = "Renamed")))
            assertFalse(target.getSharedPreferences(file, 0).contains("uml:$id"))
        } finally {
            target.deleteSharedPreferences(file)
        }
    }

    @Test fun failedProbeAndChromiumUpgradeFallBackIndependently() {
        val target = InstrumentationRegistry.getInstrumentation().targetContext
        val preferences = "graphics-acceleration-test"
        val context = object : ContextWrapper(target) {
            override fun getSharedPreferences(name: String, mode: Int) =
                target.getSharedPreferences(preferences, mode)
        }
        target.deleteSharedPreferences(preferences)
        val chromium = File.createTempFile("gpu-policy-", ".bin", target.cacheDir)
        try {
            val acceleration = GraphicsAcceleration(context)
            acceleration.checkChromiumVersion(chromium)
            acceleration.record(GpuPath.WAYLAND, GpuResult(true, "Adreno"))
            acceleration.record(GpuPath.X11, GpuResult(false, "EGL timeout"))
            acceleration.record(GpuPath.CHROMIUM, GpuResult(true, "Adreno", ChromiumBackend.WAYLAND))
            assertEquals(GpuPath.WAYLAND, acceleration.backend(GpuPath.WAYLAND))
            assertNull(acceleration.backend(GpuPath.X11))
            assertEquals(ChromiumBackend.WAYLAND, acceleration.chromiumBackend(chromium))

            val restored = GraphicsAcceleration(context)
            assertEquals(ChromiumBackend.WAYLAND, restored.chromiumBackend(chromium))
            assertFalse(restored.canProbeChromium(ChromiumBackend.WAYLAND_BGRA))
            restored.record(GpuPath.WAYLAND, GpuResult(true, "Adreno (TM) 840", bgraTextureVerified = true))
            assertTrue(restored.canProbeChromium(ChromiumBackend.WAYLAND_BGRA))
            assertFalse(restored.canProbeChromium(ChromiumBackend.XWAYLAND_BGRA))
            restored.record(GpuPath.CHROMIUM, GpuResult(true, "Adreno", ChromiumBackend.WAYLAND_BGRA))
            assertEquals(ChromiumBackend.WAYLAND_BGRA, GraphicsAcceleration(context).chromiumBackend(chromium))
            assertNull(restored.chromiumBackend(chromium, ChromiumRendering.SOFTWARE))
            restored.record(GpuPath.X11, GpuResult(true, "Adreno (TM) 840", bgraTextureVerified = true))
            restored.record(GpuPath.CHROMIUM, GpuResult(true, "Adreno", ChromiumBackend.WAYLAND_COMPOSITING_BGRA,
                softwareCompositor = ChromiumBackend.WAYLAND,
                xwaylandCompositor = ChromiumBackend.XWAYLAND_COMPOSITING_BGRA))
            val withCompositing = GraphicsAcceleration(context)
            assertEquals(ChromiumBackend.WAYLAND_COMPOSITING_BGRA, withCompositing.chromiumBackend(chromium))
            assertEquals(ChromiumBackend.XWAYLAND_COMPOSITING_BGRA,
                withCompositing.chromiumBackend(chromium, ChromiumRendering.XWAYLAND_COMPOSITING))
            assertEquals(ChromiumBackend.WAYLAND,
                withCompositing.chromiumBackend(chromium, ChromiumRendering.SOFTWARE_COMPOSITING))
            assertNull(withCompositing.chromiumBackend(chromium, ChromiumRendering.SOFTWARE))
            withCompositing.record(GpuPath.WAYLAND, GpuResult(true, "Adreno"))
            assertEquals(ChromiumBackend.XWAYLAND_COMPOSITING_BGRA, withCompositing.chromiumBackend(chromium))
            withCompositing.record(GpuPath.X11, GpuResult(false, "EGL timeout"))
            assertEquals(ChromiumBackend.WAYLAND, withCompositing.chromiumBackend(chromium))
            withCompositing.record(GpuPath.WAYLAND, GpuResult(false, "EGL timeout"))
            assertNull(withCompositing.chromiumBackend(chromium))
            restored.record(GpuPath.X11, GpuResult(true, "Adreno"))
            restored.record(GpuPath.CHROMIUM, GpuResult(true, "Adreno", ChromiumBackend.XWAYLAND))
            assertEquals(ChromiumBackend.XWAYLAND, GraphicsAcceleration(context).chromiumBackend(chromium))
            restored.record(GpuPath.CHROMIUM, GpuResult(true, "Adreno", ChromiumBackend.XWAYLAND, webGl2Only = true))
            val partial = GraphicsAcceleration(context)
            assertNull(partial.chromiumBackend(chromium))
            assertNull(partial.chromiumBackend(chromium, ChromiumRendering.SOFTWARE))
            assertEquals(ChromiumBackend.XWAYLAND, partial.chromiumBackend(chromium, ChromiumRendering.WEBGL2))
            chromium.writeText("changed")
            assertNull(partial.chromiumBackend(chromium, ChromiumRendering.WEBGL2))
            assertEquals(GpuPath.X11, restored.backend(GpuPath.X11))

            restored.setAutomaticMode(false)
            assertNull(restored.backend(GpuPath.X11))
            assertNull(GraphicsAcceleration(context).backend(GpuPath.X11))
        } finally {
            chromium.delete()
            target.deleteSharedPreferences(preferences)
        }
    }
}
