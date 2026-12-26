package dev.warpterminal.mobile

import android.content.Context
import android.graphics.Canvas
import android.graphics.Typeface
import android.text.Editable
import android.text.InputType
import android.text.Selection
import android.text.SpannableStringBuilder
import android.view.GestureDetector
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputMethodManager
import androidx.core.graphics.withClip
import com.termux.terminal.KeyHandler
import com.termux.terminal.TextStyle
import com.termux.terminal.TerminalColors
import com.termux.view.TerminalRenderer

internal class TerminalGrid(context: Context, private val tab: TerminalTab, fontPx: Int) : View(context) {
    var clipboardSync = true
    var lightSurface = false
        set(value) {
            if (field == value) return
            field = value
            postInvalidateOnAnimation()
        }
    private val savedColors = IntArray(TextStyle.NUM_INDEXED_COLORS)
    private var renderedFontPx = fontPx
    private var renderer = renderer(fontPx)

    fun setFontPixels(value: Int) {
        if (renderedFontPx == value) return
        renderedFontPx = value
        renderer = renderer(value)
        resize(tab, renderer, width, height)
        scrollDistance = 0f
        invalidate()
    }

    private var topRow = 0
    private var scrollDistance = 0f
    private var alternateScroll = 0f
    private val gestures = GestureDetector(context, object : GestureDetector.SimpleOnGestureListener() {
        override fun onDown(event: MotionEvent) = true
        override fun onSingleTapUp(event: MotionEvent): Boolean {
            showKeyboard()
            return performClick()
        }
        override fun onScroll(first: MotionEvent?, second: MotionEvent, dx: Float, dy: Float): Boolean {
            if (!tab.emulator.isAlternateBufferActive) scrollByPixels(dy)
            return true
        }
    })

    private fun scrollByPixels(distance: Float) {
        scrollDistance += distance
        val rows = (scrollDistance / renderer.fontLineSpacing).toInt()
        if (rows != 0) {
            scrollDistance -= rows * renderer.fontLineSpacing
            topRow = (topRow + rows).coerceIn(-tab.emulator.screen.activeTranscriptRows, 0)
            invalidate()
        }
    }

    init {
        isFocusable = true
        isFocusableInTouchMode = true
        contentDescription = "Linux 终端网格"
    }

    override fun onTouchEvent(event: MotionEvent): Boolean =
        if (event.isTouchpadScroll()) scrollGesture(event) else gestures.onTouchEvent(event)
    override fun performClick(): Boolean { super.performClick(); return true }
    override fun onCheckIsTextEditor() = true

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        tab.grids.add(this)
        requestFocus()
    }

    override fun onDetachedFromWindow() {
        tab.grids.remove(this)
        super.onDetachedFromWindow()
    }

    fun showKeyboard() {
        requestFocus()
        context.getSystemService(InputMethodManager::class.java).showSoftInput(this, 0)
    }

    override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection {
        outAttrs.inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE or
            InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI or EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
        return object : BaseInputConnection(this, true) {
            private val composing = SpannableStringBuilder().apply { Selection.setSelection(this, 0) }

            override fun getEditable(): Editable = composing

            override fun commitText(text: CharSequence?, newCursorPosition: Int): Boolean {
                sendText(text?.toString() ?: "")
                clearComposition()
                return true
            }

            override fun finishComposingText(): Boolean {
                sendText(composing.toString())
                clearComposition()
                return super.finishComposingText()
            }

            override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
                if (composing.isNotEmpty()) return super.deleteSurroundingText(beforeLength, afterLength)
                repeat(beforeLength.coerceIn(0, 32)) { tab.key(KeyEvent.KEYCODE_DEL) }
                repeat(afterLength.coerceIn(0, 32)) { tab.key(KeyEvent.KEYCODE_FORWARD_DEL) }
                return true
            }

            override fun sendKeyEvent(event: KeyEvent): Boolean = dispatchKeyEvent(event)

            private fun clearComposition() {
                removeComposingSpans(composing)
                composing.clear()
                Selection.setSelection(composing, 0)
            }
        }
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (event.isCtrlPressed && event.isShiftPressed && !event.isAltPressed) {
            when (keyCode) {
                KeyEvent.KEYCODE_V -> {
                    if (event.repeatCount == 0) LinuxClipboard.read(this)?.let(tab::paste)
                    return true
                }
                KeyEvent.KEYCODE_C -> {
                    if (event.repeatCount == 0) copyVisible()
                    return true
                }
            }
        }
        var mode = 0
        if (event.isCtrlPressed) mode = mode or KeyHandler.KEYMOD_CTRL
        if (event.isAltPressed) mode = mode or KeyHandler.KEYMOD_ALT
        if (event.isShiftPressed) mode = mode or KeyHandler.KEYMOD_SHIFT
        if (tab.key(keyCode, mode)) return true
        val character = event.getUnicodeChar(event.metaState and KeyEvent.META_CTRL_MASK.inv())
        if (character <= 0 || !Character.isValidCodePoint(character)) return super.onKeyDown(keyCode, event)
        if (event.isAltPressed) tab.input(byteArrayOf(27))
        if (event.isCtrlPressed) tab.control()
        sendText(String(Character.toChars(character)))
        return true
    }

    private fun sendText(text: String) {
        topRow = 0
        if (text.isNotEmpty()) tab.text(text.replace('\n', '\r'))
    }

    fun copyVisible() {
        val emulator = tab.emulator
        LinuxClipboard.copy(this, emulator.screen.getSelectedText(0, topRow, emulator.mColumns,
            topRow + emulator.mRows - 1).trimEnd())
    }

    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        if (event.isTouchpadScroll()) return scrollGesture(event)
        if (event.actionMasked != MotionEvent.ACTION_SCROLL) return super.onGenericMotionEvent(event)
        val distance = -event.getAxisValue(MotionEvent.AXIS_VSCROLL) * renderer.fontLineSpacing * 3
        if (distance == 0f) return false
        if (tab.emulator.isAlternateBufferActive) {
            tab.key(if (distance < 0) KeyEvent.KEYCODE_DPAD_UP else KeyEvent.KEYCODE_DPAD_DOWN)
        } else {
            scrollByPixels(distance)
        }
        return true
    }

    private fun scrollGesture(event: MotionEvent): Boolean {
        val distance = event.totalAxis(MotionEvent.AXIS_GESTURE_SCROLL_Y_DISTANCE)
        if (event.actionMasked == MotionEvent.ACTION_DOWN) alternateScroll = 0f
        if (tab.emulator.isAlternateBufferActive) {
            alternateScroll += distance
            val rows = (alternateScroll / renderer.fontLineSpacing).toInt()
            alternateScroll -= rows * renderer.fontLineSpacing
            repeat(kotlin.math.abs(rows.coerceIn(-20, 20))) {
                tab.key(if (rows < 0) KeyEvent.KEYCODE_DPAD_UP else KeyEvent.KEYCODE_DPAD_DOWN)
            }
        } else {
            scrollByPixels(distance)
        }
        return true
    }

    override fun onSizeChanged(width: Int, height: Int, oldWidth: Int, oldHeight: Int) {
        super.onSizeChanged(width, height, oldWidth, oldHeight)
        resize(tab, renderer, width, height)
    }

    override fun onDraw(canvas: Canvas) {
        val emulator = tab.emulator
        if (emulator.isAlternateBufferActive) topRow = 0
        topRow = topRow.coerceIn(-emulator.screen.activeTranscriptRows, 0)
        val colors = emulator.mColors.mCurrentColors
        val defaults = TerminalColors.COLOR_SCHEME.mDefaultColors
        // Change only the default shell palette for the duration of this draw.
        // Alternate-screen TUIs and OSC-selected backgrounds keep their own colors.
        val light = lightSurface && !emulator.isAlternateBufferActive &&
            colors[TextStyle.COLOR_INDEX_BACKGROUND] == defaults[TextStyle.COLOR_INDEX_BACKGROUND]
        if (light) {
            colors.copyInto(savedColors)
            for (i in lightAnsi.indices) if (colors[i] == defaults[i]) colors[i] = lightAnsi[i]
            colors[TextStyle.COLOR_INDEX_BACKGROUND] = android.graphics.Color.WHITE
            if (colors[TextStyle.COLOR_INDEX_FOREGROUND] == defaults[TextStyle.COLOR_INDEX_FOREGROUND]) {
                colors[TextStyle.COLOR_INDEX_FOREGROUND] = 0xff171d21.toInt()
            }
            if (colors[TextStyle.COLOR_INDEX_CURSOR] == defaults[TextStyle.COLOR_INDEX_CURSOR]) {
                colors[TextStyle.COLOR_INDEX_CURSOR] = 0xff0075ac.toInt()
            }
        }
        try {
            canvas.withClip(0, 0, width, height) {
                drawColor(colors[TextStyle.COLOR_INDEX_BACKGROUND])
                renderer.render(emulator, this, topRow, -1, -1, -1, -1)
            }
        } finally {
            if (light) savedColors.copyInto(colors)
        }
    }

    companion object {
        private val lightAnsi = intArrayOf(
            0x171D21, 0xB3261E, 0x246B2D, 0x825600, 0x005BA1, 0x8D348C, 0x006B72, 0x48535C,
            0x59636B, 0xCB2F28, 0x007837, 0x936000, 0x0075AC, 0xAC258B, 0x00777D, 0x59636B,
        ).map { it or 0xff000000.toInt() }.toIntArray()

        fun renderer(fontPx: Int) = TerminalRenderer(fontPx.coerceAtLeast(1), Typeface.MONOSPACE)

        fun resize(tab: TerminalTab, renderer: TerminalRenderer, width: Int, height: Int) {
            if (width <= 0 || height <= 0) return
            val cellWidth = renderer.fontWidth.coerceAtLeast(1f)
            val cellHeight = renderer.fontLineSpacing.coerceAtLeast(1)
            tab.resize((width / cellWidth).toInt().coerceIn(4, 500), (height / cellHeight).coerceIn(4, 250),
                cellWidth.toInt(), cellHeight)
        }
    }
}
