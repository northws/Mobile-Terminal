package dev.warpterminal.mobile

import android.hardware.display.DisplayManager
import android.os.Build
import android.util.Log
import android.view.Surface
import android.view.Window
import kotlin.math.roundToInt
import me.phie.tawc.compositor.NativeBridge

internal fun umlRefreshTarget(rates: Iterable<Float>): Float =
    rates.filter { it > 60.01f && it <= 120.01f }.maxOrNull() ?: 0f

internal fun umlRefreshMhz(hz: Float): Int? =
    hz.takeIf { it in 10f..240.01f }?.let { (it * 1000).roundToInt().coerceAtMost(240_000) }

internal class UmlRefresh(private val view: GraphicsView, private val window: Window) :
    DisplayManager.DisplayListener {
    private val manager = view.context.getSystemService(DisplayManager::class.java)
    private var listening = false
    private var original = 0f
    private var requested = 0f
    private var reported = 0

    fun start() {
        if (!listening) {
            original = window.attributes.preferredRefreshRate
            listening = true
            if (Build.VERSION.SDK_INT >= 36) {
                manager.registerDisplayListener(view.context.mainExecutor,
                    DisplayManager.EVENT_TYPE_DISPLAY_CHANGED or DisplayManager.EVENT_TYPE_DISPLAY_REFRESH_RATE, this)
            } else {
                manager.registerDisplayListener(this, view.handler)
            }
        }
        update()
    }

    fun stop() {
        if (!listening) return
        listening = false
        manager.unregisterDisplayListener(this)
        vote(0f)
        reported = 0
    }

    override fun onDisplayAdded(displayId: Int) = Unit
    override fun onDisplayRemoved(displayId: Int) = Unit
    override fun onDisplayChanged(displayId: Int) {
        if (listening && view.display?.displayId == displayId) update()
    }

    private fun update() {
        if (!view.hasWindowFocus() || !NativeBridge.isAttached(view)) return
        val display = view.display ?: return
        val mode = display.mode
        vote(umlRefreshTarget(display.supportedModes.filter {
            it.physicalWidth == mode.physicalWidth && it.physicalHeight == mode.physicalHeight
        }.map { it.refreshRate }))
        val mhz = umlRefreshMhz(display.refreshRate) ?: return
        if (mhz == reported) return
        reported = mhz
        NativeBridge.nativeSetOutputRefreshRate(mhz)
        if (Log.isLoggable("UmlFrame", Log.DEBUG)) {
            Log.d("UmlFrame", "targetHz=$requested outputMhz=$mhz")
        }
    }

    private fun vote(hz: Float) {
        if (requested == hz) return
        val params = window.attributes
        val prior = requested
        requested = hz
        if (hz != 0f || params.preferredRefreshRate == prior) {
            params.preferredRefreshRate = if (hz == 0f) original else hz
            window.attributes = params
        }
        val surface = view.holder.surface
        if (Build.VERSION.SDK_INT >= 30 && surface.isValid) {
            runCatching { surface.setFrameRate(hz, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT) }
        }
    }
}
