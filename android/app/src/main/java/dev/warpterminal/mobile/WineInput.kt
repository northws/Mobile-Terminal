package dev.warpterminal.mobile

import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.inputmethod.BaseInputConnection
import java.io.Closeable
import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteOrder
import java.nio.channels.FileChannel
import kotlin.math.roundToInt
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.launch

internal class WinePad(container: File) {
    // Same layout as scripts/wine-xinput.c. Wine maps this file once per process.
    private val data = RandomAccessFile(File(container, "home/.wine/drive_c/windows/mt-pad.bin"), "rw").use {
        it.setLength(20)
        it.channel.map(FileChannel.MapMode.READ_WRITE, 0, 20).order(ByteOrder.LITTLE_ENDIAN)
    }
    // Volatile stores and read-modify-write provide ordering on Android 10+.
    private val sequence = java.util.concurrent.atomic.AtomicInteger()
    private var keys = 0
    private var hat = 0
    private var leftTrigger = 0
    private var rightTrigger = 0
    private var device: Int? = null
    private val sticks = ShortArray(4)
    init { reset() }

    private fun update() {
        data.putInt(0, sequence.incrementAndGet())
        sequence.getAndAdd(0)
        data.putInt(4, if (device == null) 0 else 1)
        data.putShort(8, (keys or hat).toShort())
        data.put(10, (if (keys and 0x10000 != 0) 255 else leftTrigger).toByte())
        data.put(11, (if (keys and 0x20000 != 0) 255 else rightTrigger).toByte())
        for (i in sticks.indices) data.putShort(12 + i * 2, sticks[i])
        data.putInt(0, sequence.incrementAndGet())
    }

    fun reset(id: Int? = null) {
        if (id != null && id != device) return
        device = null
        keys = 0
        hat = 0
        sticks.fill(0)
        leftTrigger = 0
        rightTrigger = 0
        update()
    }

    fun key(event: KeyEvent): Boolean {
        if (!event.isFromSource(InputDevice.SOURCE_GAMEPAD) && !event.isFromSource(InputDevice.SOURCE_JOYSTICK) &&
            event.device?.supportsSource(InputDevice.SOURCE_GAMEPAD) != true) return false
        val mask = when (event.keyCode) {
            KeyEvent.KEYCODE_DPAD_UP -> 1
            KeyEvent.KEYCODE_DPAD_DOWN -> 2
            KeyEvent.KEYCODE_DPAD_LEFT -> 4
            KeyEvent.KEYCODE_DPAD_RIGHT -> 8
            KeyEvent.KEYCODE_BUTTON_START -> 0x10
            KeyEvent.KEYCODE_BUTTON_SELECT -> 0x20
            KeyEvent.KEYCODE_BUTTON_THUMBL -> 0x40
            KeyEvent.KEYCODE_BUTTON_THUMBR -> 0x80
            KeyEvent.KEYCODE_BUTTON_L1 -> 0x100
            KeyEvent.KEYCODE_BUTTON_R1 -> 0x200
            KeyEvent.KEYCODE_BUTTON_A -> 0x1000
            KeyEvent.KEYCODE_BUTTON_B -> 0x2000
            KeyEvent.KEYCODE_BUTTON_X -> 0x4000
            KeyEvent.KEYCODE_BUTTON_Y -> 0x8000
            KeyEvent.KEYCODE_BUTTON_L2 -> 0x10000
            KeyEvent.KEYCODE_BUTTON_R2 -> 0x20000
            else -> return false
        }
        if (device != null && device != event.deviceId) return false
        device = event.deviceId
        keys = if (event.action == KeyEvent.ACTION_DOWN) keys or mask else keys and mask.inv()
        update()
        return true
    }

    fun motion(event: MotionEvent): Boolean {
        if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK) || event.actionMasked != MotionEvent.ACTION_MOVE) return false
        if (device != null && device != event.deviceId) return false
        device = event.deviceId
        fun axis(code: Int) = event.getAxisValue(code).coerceIn(-1f, 1f)
        fun stick(value: Float) = (value * if (value < 0) 32768 else 32767).roundToInt().toShort()
        sticks[0] = stick(axis(MotionEvent.AXIS_X))
        sticks[1] = stick(-axis(MotionEvent.AXIS_Y))
        sticks[2] = stick(axis(MotionEvent.AXIS_Z))
        sticks[3] = stick(-axis(MotionEvent.AXIS_RZ))
        leftTrigger = (maxOf(0f, axis(MotionEvent.AXIS_LTRIGGER), axis(MotionEvent.AXIS_BRAKE)) * 255).roundToInt()
        rightTrigger = (maxOf(0f, axis(MotionEvent.AXIS_RTRIGGER), axis(MotionEvent.AXIS_GAS)) * 255).roundToInt()
        val x = axis(MotionEvent.AXIS_HAT_X)
        val y = axis(MotionEvent.AXIS_HAT_Y)
        hat = (if (y < -.5f) 1 else if (y > .5f) 2 else 0) or (if (x < -.5f) 4 else if (x > .5f) 8 else 0)
        update()
        return true
    }
}

// Explorer prefixes the desktop title with the name supplied to /desktop.
internal fun officeDesktopName(title: String): String? = when (title) {
    "Word - Wine Desktop", "Excel - Wine Desktop", "PowerPoint - Wine Desktop" -> title.substringBefore(" - ")
    else -> null
}

internal fun existingOfficeTab(tabs: List<GraphicsTab>, container: Int, shortcut: String?): Int? {
    if (shortcut == null || !shortcut.startsWith(WineSessions.OFFICE_LINK)) return null
    val name = shortcut.removePrefix(WineSessions.OFFICE_LINK)
    return tabs.firstOrNull { tab ->
        tab.wineContainer == container && !tab.pending && tab.error == null && officeDesktopName(tab.title) == name
    }?.id
}

// XWayland has no text-input-v3 channel. Keep candidates in Android's editor,
// then send only committed UTF-16 units to the focused Windows application.
internal class WineIme(private val wine: WineRuntime, private val container: File, scope: CoroutineScope) : Closeable {
    private val commits = Channel<Pair<GraphicsView, String>>(64)
    @Volatile private var helper: Process? = null
    init {
        scope.launch(Dispatchers.IO) {
            try {
                var desktop: String? = null
                for ((owner, text) in commits) {
                    if (!owner.wineFocused) continue
                    try {
                        val target = owner.wineDesktop
                        if (target != desktop) {
                            stopHelper()
                            desktop = target
                        }
                        val process = helper?.takeIf { it.isAlive }
                            ?: wine.run(container, listOfNotNull("C:\\windows\\mt-ime.exe", target)).also { helper = it }
                        if (!owner.wineFocused || owner.wineDesktop != target) continue
                        process.outputStream.write(text.toByteArray(Charsets.UTF_16LE))
                        process.outputStream.flush()
                    } catch (_: java.io.IOException) { stopHelper() }
                }
            } finally { helper?.destroy() }
        }
    }
    fun send(owner: GraphicsView, text: String) = owner.wineFocused && commits.trySend(owner to text).isSuccess
    fun stopHelper() { helper?.destroy(); helper = null }
    override fun close() { commits.cancel(); stopHelper() }
}

internal class WineInputConnection(private val view: GraphicsView, private val ime: WineIme) : BaseInputConnection(view, true) {
    private var candidate = ""
    override fun setComposingText(text: CharSequence?, newCursorPosition: Int): Boolean {
        candidate = text?.toString().orEmpty()
        return super.setComposingText(text, newCursorPosition)
    }
    override fun commitText(text: CharSequence?, newCursorPosition: Int): Boolean {
        candidate = ""
        editable?.clear()
        return text.isNullOrEmpty() || ime.send(view, text.toString())
    }
    override fun finishComposingText(): Boolean {
        val pending = candidate
        super.finishComposingText()
        return commitText(pending, 1)
    }
    override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
        if (candidate.isNotEmpty()) return super.deleteSurroundingText(beforeLength, afterLength)
        if (beforeLength > 0 && !ime.send(view, "\b".repeat(beforeLength.coerceAtMost(1024)))) return false
        repeat(afterLength.coerceIn(0, 1024)) {
            view.dispatchKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_FORWARD_DEL))
            view.dispatchKeyEvent(KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_FORWARD_DEL))
        }
        return true
    }
    override fun performEditorAction(actionCode: Int) = ime.send(view, "\n")
    override fun closeConnection() { candidate = ""; super.closeConnection() }
}
