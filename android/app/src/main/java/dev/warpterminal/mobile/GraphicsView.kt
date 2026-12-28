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

internal class GraphicsView(context: Context, val windowId: String, private val detached: Boolean,
    waylandWindow: android.view.Window? = null) : SurfaceView(context), SurfaceHolder.Callback {
    private val refresh = waylandWindow?.let { UmlRefresh(this, it) }
    var automaticIme = false
    var wineWindow = false
    private val wheel = WineWheel()
    var wineIme: WineIme? = null
    @Volatile var wineDesktop: String? = null
    var winePad: WinePad? = null
    @Volatile var wineFocused = false
        private set
    private var wineInput: WineInputConnection? = null
    private val devices = context.getSystemService(android.hardware.input.InputManager::class.java)
    private val deviceListener = object : android.hardware.input.InputManager.InputDeviceListener {
        override fun onInputDeviceAdded(id: Int) = Unit
        override fun onInputDeviceChanged(id: Int) = Unit
        override fun onInputDeviceRemoved(id: Int) { winePad?.reset(id) }
    }
    var clipboardSync = true
        set(value) {
            if (field == value) return
            field = value
            LinuxClipboard.focus(this, ready && value && hasWindowFocus() && NativeBridge.isAttached(this))
        }
    private var lastPress = -1L

    // A guest can focus an editor before its first frame. Preserve explicit tap
    // requests even when the user opts out of unsolicited keyboard popups.
    fun onGuestKeyboardRequest() {
        if (automaticIme || lastPress >= 0 && android.os.SystemClock.uptimeMillis() - lastPress in 0..1000) {
            showKeyboard()
        }
    }
    private var ready = false
    var wineScale = WineScale.SYSTEM
        set(value) {
            if (field == value) return
            field = value
            if (ready && NativeBridge.isAttached(this)) {
                removeCallbacks(resize)
                post(resize)
            }
        }
    var rasterScale = 0
        set(value) {
            if (field == value) return
            field = value
            if (ready && NativeBridge.isAttached(this)) NativeBridge.nativeSetBufferScale(windowId, value)
        }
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
            NativeBridge.nativeOnActivitySurfaceChanged(windowId, surfaceWidth, surfaceHeight, wineScale.factor)
        }
    }
    private var input: TawcInputConnection? = null
    private var inputType = EditorInfo.TYPE_CLASS_TEXT
    private var inputOptions = 0
    private var buttons = 0
    private var mouseReported = false
    private var currentIcon = -1
    private val cursor = TouchpadCursor(this)
    var touchpad = false
        set(value) {
            if (field == value) return
            cancelInput()
            field = value
            if (value && ready && hasWindowFocus()) moveCursor(0f, 0f, android.os.SystemClock.uptimeMillis())
        }
    private val pressedKeys = mutableSetOf<Int>()
    private var scrolling = false
    private val scrollEnd = Runnable {
        if (scrolling) {
            scrolling = false
            scroll(0f, 0f, true, android.os.SystemClock.uptimeMillis())
        }
    }

    // Wine's older Wayland driver only listens to axis_discrete. XWayland also
    // needs wheel detents to produce buttons 4–7 for Windows applications.
    private fun scroll(vertical: Float, horizontal: Float, stop: Boolean, time: Long) {
        if (wineWindow) {
            if (stop) return wheel.reset()
            wheel.move(vertical, horizontal) { v, h ->
                NativeBridge.nativeOnPointerEvent(windowId, 2, 0f, 0f, 0, false,
                    v, h, false, false, time)
            }
        } else NativeBridge.nativeOnPointerEvent(windowId, 2, 0f, 0f, 0, false,
            vertical, horizontal, true, stop, time)
    }

    private fun reportMouse() {
        if (!mouseReported) {
            NativeBridge.nativeOnMouseAttachedChanged(true)
            mouseReported = true
        }
    }

    private fun moveCursor(dx: Float, dy: Float, time: Long) {
        reportMouse()
        cursor.move(dx, dy)
        point(cursor.positionX, cursor.positionY, time)
    }

    private val gestures = GraphicsTouch(this,
        touch = { action, id, x, y, time -> NativeBridge.nativeOnTouchEvent(windowId, action, id, x, y, time) },
        point = ::point,
        axis = ::scroll,
        contextClick = { x, y, time ->
            point(x, y, time)
            for (pressed in listOf(true, false)) {
                NativeBridge.nativeOnPointerEvent(windowId, 1, x, y, MotionEvent.BUTTON_SECONDARY,
                    pressed, 0f, 0f, false, false, time)
            }
        },
        relativeMove = ::moveCursor,
        relativeButton = { button, pressed, time ->
            NativeBridge.nativeOnPointerEvent(windowId, 1, cursor.positionX, cursor.positionY,
                button, pressed, 0f, 0f, false, false, time)
        })

    private fun cancelInput() {
        gestures.cancel()
        wheel.reset()
        cursor.hide()
        removeCallbacks(scrollEnd)
        scrollEnd.run()
        if (ready && NativeBridge.isAttached(this)) {
            syncButtons(0, android.os.SystemClock.uptimeMillis())
            for (code in pressedKeys) NativeBridge.nativeOnHardwareKeyEvent(windowId, code, false, 0)
        }
        pressedKeys.clear()
    }

    private fun point(x: Float, y: Float, time: Long) {
        NativeBridge.nativeOnPointerEvent(windowId, 0, x, y, 0, false, 0f, 0f, false, false, time)
    }

    init {
        contentDescription = "图形窗口"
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
                if (refresh == null && android.os.Build.VERSION.SDK_INT >= 30) {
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
            NativeBridge.nativeRegisterActivitySurface(windowId, holder.surface, width, height, rasterScale, wineScale.factor)
            updateFocus()
        }
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) { releaseSurface() }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        devices.registerInputDeviceListener(deviceListener, null)
    }

    override fun onDetachedFromWindow() {
        devices.unregisterInputDeviceListener(deviceListener)
        releaseSurface()
        super.onDetachedFromWindow()
    }

    private fun releaseSurface() {
        if (wineFocused) winePad?.reset()
        wineFocused = false
        wineInput?.closeConnection()
        wineInput = null
        refresh?.stop()
        LinuxClipboard.focus(this, false)
        removeCallbacks(endResize)
        endResize.run()
        removeCallbacks(resize)
        cancelInput()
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
        if (!hasWindowFocus && wineFocused) winePad?.reset()
        wineFocused = false
        if (!hasWindowFocus) cancelInput()
        updateFocus()
    }

    private fun updateFocus() {
        if (ready && NativeBridge.isAttached(this)) {
            val focused = hasWindowFocus()
            wineFocused = focused
            if (focused) refresh?.start() else refresh?.stop()
            NativeBridge.nativeOnActivityFocusChanged(windowId, focused)
            LinuxClipboard.focus(this, focused && clipboardSync)
            if (focused) requestFocus()
            if (focused && touchpad) moveCursor(0f, 0f, android.os.SystemClock.uptimeMillis())
        }
    }

    override fun onCheckIsTextEditor() = true

    override fun onCreateInputConnection(attrs: EditorInfo): InputConnection {
        attrs.inputType = inputType
        attrs.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN or EditorInfo.IME_ACTION_NONE or inputOptions
        wineIme?.let { ime -> return WineInputConnection(this, ime).also { wineInput = it } }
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

    override fun dispatchKeyEventPreIme(event: KeyEvent): Boolean =
        (touchpad && event.device?.isExternal == true && hardwareKey(event)) || super.dispatchKeyEventPreIme(event)

    override fun dispatchKeyEvent(event: KeyEvent): Boolean = hardwareKey(event) || super.dispatchKeyEvent(event)

    private fun hardwareKey(event: KeyEvent): Boolean {
        if (wineFocused && winePad?.key(event) == true) return true
        if (event.isFromSource(InputDevice.SOURCE_MOUSE) &&
            (event.keyCode == KeyEvent.KEYCODE_BACK || event.keyCode == KeyEvent.KEYCODE_FORWARD)) return true
        val down = event.action == KeyEvent.ACTION_DOWN
        if (ready && NativeBridge.isAttached(this) && event.keyCode != KeyEvent.KEYCODE_BACK &&
            (down || event.action == KeyEvent.ACTION_UP) &&
            NativeBridge.nativeOnHardwareKeyEvent(windowId, event.keyCode, down, event.repeatCount)
        ) {
            if (down) pressedKeys.add(event.keyCode) else pressedKeys.remove(event.keyCode)
            return true
        }
        return false
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (!ready || !NativeBridge.isAttached(this)) return false
        if (event.isTouchpadScroll()) return fingerScroll(event)
        if (event.actionMasked == MotionEvent.ACTION_DOWN) {
            requestFocus()
            if (!touchpad && !event.isFromSource(InputDevice.SOURCE_MOUSE) &&
                !event.isFromSource(InputDevice.SOURCE_TOUCHPAD)) lastPress = event.eventTime
        }
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) return pointer(event)
        val action = event.actionMasked
        val pad = event.isFromSource(InputDevice.SOURCE_TOUCHPAD)
        if (gestures.active || pad || (event.isFromSource(InputDevice.SOURCE_TOUCHSCREEN) &&
                event.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER)) {
            if ((pad || touchpad) && action == MotionEvent.ACTION_DOWN) moveCursor(0f, 0f, event.eventTime)
            gestures.handle(event, pad || touchpad)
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
            if (event.isTouchpadScroll()) fingerScroll(event) else pointer(event)
        } else super.onHoverEvent(event)

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean =
        (wineFocused && winePad?.motion(event) == true) || super.dispatchGenericMotionEvent(event)

    override fun onGenericMotionEvent(event: MotionEvent): Boolean =
        when {
            !ready || !NativeBridge.isAttached(this) -> super.onGenericMotionEvent(event)
            event.isTouchpadScroll() -> fingerScroll(event)
            event.isFromSource(InputDevice.SOURCE_MOUSE) -> pointer(event)
            event.isFromSource(InputDevice.SOURCE_TOUCHPAD) -> {
                if (event.actionMasked == MotionEvent.ACTION_SCROLL) pointer(event) else onTouchEvent(event)
            }
            else -> super.onGenericMotionEvent(event)
        }

    private fun fingerScroll(event: MotionEvent): Boolean {
        reportMouse()
        if (event.actionMasked == MotionEvent.ACTION_DOWN) {
            cursor.hide()
            point(event.x, event.y, event.eventTime)
        }
        val detent = 15f * resources.displayMetrics.density
        val horizontal = event.totalAxis(MotionEvent.AXIS_GESTURE_SCROLL_X_DISTANCE)
        val vertical = event.totalAxis(MotionEvent.AXIS_GESTURE_SCROLL_Y_DISTANCE)
        removeCallbacks(scrollEnd)
        if (horizontal != 0f || vertical != 0f) {
            scrolling = true
            scroll(-vertical / detent, horizontal / detent, false, event.eventTime)
        }
        if (event.actionMasked == MotionEvent.ACTION_UP || event.actionMasked == MotionEvent.ACTION_CANCEL) {
            scrollEnd.run()
        } else postDelayed(scrollEnd, 160)
        return true
    }

    private fun pointer(event: MotionEvent): Boolean {
        if (event.actionMasked == MotionEvent.ACTION_HOVER_EXIT) return true
        reportMouse()
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) {
            cursor.hide()
            point(event.x, event.y, event.eventTime)
        }
        if (event.actionMasked == MotionEvent.ACTION_SCROLL) {
            val pad = event.isFromSource(InputDevice.SOURCE_TOUCHPAD) ||
                event.device?.supportsSource(InputDevice.SOURCE_TOUCHPAD) == true ||
                event.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER
            val v = event.totalAxis(MotionEvent.AXIS_VSCROLL)
            val h = event.totalAxis(MotionEvent.AXIS_HSCROLL)
            if (pad || wineWindow) {
                scrolling = true
                removeCallbacks(scrollEnd)
                postDelayed(scrollEnd, 160)
                scroll(v, h, false, event.eventTime)
            } else NativeBridge.nativeOnPointerEvent(windowId, 2, event.x, event.y, 0, false,
                v, h, false, false, event.eventTime)
            return true
        }
        val next = when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> event.buttonState.takeUnless { it == 0 } ?: MotionEvent.BUTTON_PRIMARY
            MotionEvent.ACTION_BUTTON_PRESS -> buttons or event.actionButton
            MotionEvent.ACTION_BUTTON_RELEASE -> buttons and event.actionButton.inv()
            MotionEvent.ACTION_CANCEL -> 0
            else -> event.buttonState
        }
        syncButtons(next, event.eventTime)
        return true
    }

    private fun syncButtons(next: Int, time: Long) {
        for (bit in 0..4) {
            val button = 1 shl bit
            if ((buttons xor next) and button != 0) {
                NativeBridge.nativeOnPointerEvent(windowId, 1, 0f, 0f, button,
                    next and button != 0, 0f, 0f, false, false, time)
            }
        }
        buttons = next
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
