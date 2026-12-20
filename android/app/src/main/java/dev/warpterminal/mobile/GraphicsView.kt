package dev.warpterminal.mobile

import android.content.Context
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.PointerIcon
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import me.phie.tawc.compositor.NativeBridge
import me.phie.tawc.compositor.TawcInputConnection

internal class GraphicsView(context: Context, val windowId: String, private val detached: Boolean) : SurfaceView(context), SurfaceHolder.Callback {
    var automaticIme = false
    private var lastPress = -1L

    // A guest can focus an editor before its first frame. Preserve explicit tap
    // requests even when the user opts out of unsolicited keyboard popups.
    fun onGuestKeyboardRequest() {
        if (automaticIme || lastPress >= 0 && android.os.SystemClock.uptimeMillis() - lastPress in 0..1000) {
            showKeyboard()
        }
    }
    private var ready = false
    private var surfaceWidth = 0
    private var surfaceHeight = 0
    private var hasRateVote = false
    private val endResize = Runnable {
        if (hasRateVote) requestRate(0f)
        hasRateVote = false
    }

    // A freeform transition can switch refresh rates while the guest is
    // redrawing. Vote only during the resize burst, never pin a display mode.
    private fun requestRate(rate: Float) {
        if (android.os.Build.VERSION.SDK_INT >= 30 && holder.surface.isValid) {
            runCatching { holder.surface.setFrameRate(rate, android.view.Surface.FRAME_RATE_COMPATIBILITY_DEFAULT) }
        }
    }

    private val resize = Runnable {
        if (ready && NativeBridge.isAttached(this)) {
            NativeBridge.nativeOnActivitySurfaceChanged(windowId, surfaceWidth, surfaceHeight)
        }
    }
    private var input: TawcInputConnection? = null
    private var inputType = EditorInfo.TYPE_CLASS_TEXT
    private var inputOptions = 0
    private var buttons = 0
    private var mouseReported = false
    private var currentIcon = -1
    private val gestures = GraphicsTouch(this,
        touch = { action, id, x, y, time -> NativeBridge.nativeOnTouchEvent(windowId, action, id, x, y, time) },
        point = ::point,
        axis = { v, h, stop, time ->
            NativeBridge.nativeOnPointerEvent(windowId, 2, 0f, 0f, 0, false, v, h, true, stop, time)
        },
        contextClick = { x, y, time ->
            point(x, y, time)
            for (pressed in listOf(true, false)) {
                NativeBridge.nativeOnPointerEvent(windowId, 1, x, y, MotionEvent.BUTTON_SECONDARY,
                    pressed, 0f, 0f, false, false, time)
            }
        })

    private fun point(x: Float, y: Float, time: Long) {
        NativeBridge.nativeOnPointerEvent(windowId, 0, x, y, 0, false, 0f, 0f, false, false, time)
    }

    init {
        contentDescription = "Linux 图形窗口"
        isFocusableInTouchMode = true
        holder.addCallback(this)
    }

    override fun surfaceCreated(holder: SurfaceHolder) = Unit

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (ready && surfaceWidth == width && surfaceHeight == height) return
        surfaceWidth = width
        surfaceHeight = height
        if (ready) {
            // Freeform maximize can report several intermediate sizes per frame.
            removeCallbacks(resize)
            // Send the final size from this layout pass without waiting for
            // a second vsync before the client can start its first redraw.
            if (detached) {
                post(resize)
                if (android.os.Build.VERSION.SDK_INT >= 30) {
                    removeCallbacks(endResize)
                    if (!hasRateVote) {
                        val peak = display?.supportedModes?.maxOfOrNull { it.refreshRate } ?: 60f
                        if (peak > 60f) {
                            requestRate(minOf(peak, 120f))
                            hasRateVote = true
                        }
                    }
                    postDelayed(endResize, 1400L)
                }
            } else postOnAnimation(resize)
        } else {
            ready = true
            NativeBridge.attach(this)
            NativeBridge.nativeRegisterActivitySurface(windowId, holder.surface, width, height)
            updateFocus()
        }
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) { releaseSurface() }

    override fun onDetachedFromWindow() {
        releaseSurface()
        super.onDetachedFromWindow()
    }

    private fun releaseSurface() {
        removeCallbacks(endResize)
        endResize.run()
        removeCallbacks(resize)
        gestures.cancel()
        if (ready && NativeBridge.isAttached(this)) {
            hideKeyboard()
            NativeBridge.nativeOnActivityFocusChanged(windowId, false)
            NativeBridge.nativeOnActivitySurfaceDestroyed(windowId)
            NativeBridge.detach(this)
        }
        input?.closeConnection()
        input = null
        ready = false
        buttons = 0
        mouseReported = false
        currentIcon = -1
    }

    override fun onWindowFocusChanged(hasWindowFocus: Boolean) {
        super.onWindowFocusChanged(hasWindowFocus)
        if (!hasWindowFocus) gestures.cancel()
        updateFocus()
    }

    private fun updateFocus() {
        if (ready && NativeBridge.isAttached(this)) {
            val focused = hasWindowFocus()
            NativeBridge.nativeOnActivityFocusChanged(windowId, focused)
            if (focused) requestFocus()
        }
    }

    override fun onCheckIsTextEditor() = true

    override fun onCreateInputConnection(attrs: EditorInfo): InputConnection {
        attrs.inputType = inputType
        attrs.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN or EditorInfo.IME_ACTION_NONE or inputOptions
        return TawcInputConnection(this).also { input = it }
    }

    fun setInputType(type: Int, options: Int) {
        if (type == inputType && options == inputOptions) return
        inputType = type
        inputOptions = options
        if (hasWindowFocus()) NativeBridge.imeOutput.restartInput(this)
    }

    fun updateEditable(text: String, start: Int, end: Int, authoritative: Boolean) {
        if (hasWindowFocus() && input === NativeBridge.activeInputConnection) {
            input?.updateFromCompositor(text, start, end, authoritative)
        }
    }

    fun showKeyboard() {
        if (hasWindowFocus()) {
            requestFocus()
            NativeBridge.imeOutput.showSoftInput(this)
        }
    }

    fun hideKeyboard() { NativeBridge.imeOutput.hideSoftInput(this) }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        val down = event.action == KeyEvent.ACTION_DOWN
        if (ready && NativeBridge.isAttached(this) && event.keyCode != KeyEvent.KEYCODE_BACK &&
            (down || event.action == KeyEvent.ACTION_UP) &&
            NativeBridge.nativeOnHardwareKeyEvent(windowId, event.keyCode, down, event.repeatCount)
        ) return true
        return super.dispatchKeyEvent(event)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (!ready || !NativeBridge.isAttached(this)) return false
        if (event.actionMasked == MotionEvent.ACTION_DOWN) lastPress = event.eventTime
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) return pointer(event)
        val action = event.actionMasked
        if (action == MotionEvent.ACTION_DOWN) requestFocus()
        if (gestures.active || (event.isFromSource(InputDevice.SOURCE_TOUCHSCREEN) &&
                event.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER)) {
            gestures.handle(event)
            return true
        }
        val indices = when (action) {
            MotionEvent.ACTION_MOVE, MotionEvent.ACTION_CANCEL -> 0 until event.pointerCount
            else -> event.actionIndex..event.actionIndex
        }
        for (i in indices) {
            NativeBridge.nativeOnTouchEvent(windowId,
                if (action == MotionEvent.ACTION_CANCEL) MotionEvent.ACTION_UP else action,
                event.getPointerId(i), event.getX(i), event.getY(i), event.eventTime)
        }
        return true
    }

    override fun onHoverEvent(event: MotionEvent): Boolean =
        if (ready && NativeBridge.isAttached(this) && event.isFromSource(InputDevice.SOURCE_MOUSE)) {
            pointer(event)
        } else super.onHoverEvent(event)

    override fun onGenericMotionEvent(event: MotionEvent): Boolean =
        if (ready && NativeBridge.isAttached(this) && event.isFromSource(InputDevice.SOURCE_MOUSE)) {
            pointer(event)
        } else super.onGenericMotionEvent(event)

    private fun pointer(event: MotionEvent): Boolean {
        if (event.actionMasked == MotionEvent.ACTION_HOVER_EXIT) return true
        if (!mouseReported) {
            NativeBridge.nativeOnMouseAttachedChanged(true)
            mouseReported = true
        }
        NativeBridge.nativeOnPointerEvent(windowId, 0, event.x, event.y, 0, false, 0f, 0f, false, false, event.eventTime)
        if (event.actionMasked == MotionEvent.ACTION_SCROLL) {
            NativeBridge.nativeOnPointerEvent(windowId, 2, event.x, event.y, 0, false,
                event.getAxisValue(MotionEvent.AXIS_VSCROLL), event.getAxisValue(MotionEvent.AXIS_HSCROLL),
                false, false, event.eventTime)
            return true
        }
        val next = when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> event.buttonState.takeUnless { it == 0 } ?: MotionEvent.BUTTON_PRIMARY
            MotionEvent.ACTION_CANCEL -> 0
            else -> event.buttonState
        }
        for (bit in 0..4) {
            val button = 1 shl bit
            if ((buttons xor next) and button != 0) {
                NativeBridge.nativeOnPointerEvent(windowId, 1, event.x, event.y, button,
                    next and button != 0, 0f, 0f, false, false, event.eventTime)
            }
        }
        buttons = next
        return true
    }

    fun updatePointer(shape: String) {
        val icon = when (shape) {
            "" -> PointerIcon.TYPE_NULL
            "text" -> PointerIcon.TYPE_TEXT
            "pointer" -> PointerIcon.TYPE_HAND
            "crosshair" -> PointerIcon.TYPE_CROSSHAIR
            "wait" -> PointerIcon.TYPE_WAIT
            else -> PointerIcon.TYPE_ARROW
        }
        if (icon == currentIcon) return
        pointerIcon = PointerIcon.getSystemIcon(context, icon)
        currentIcon = icon
    }
}
