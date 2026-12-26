package dev.warpterminal.mobile

import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import android.view.View
import me.phie.tawc.compositor.NativeBridge

internal object LinuxClipboard {
    private const val LABEL = "Mobile Terminal Linux"
    private const val LIMIT = 1024 * 1024
    @Volatile private var owner: GraphicsView? = null
    private val listener = ClipboardManager.OnPrimaryClipChangedListener { announce() }

    private val View.manager get() = context.getSystemService(ClipboardManager::class.java)

    fun focus(view: GraphicsView, enabled: Boolean) {
        if (enabled && view !== owner) {
            owner?.manager?.removePrimaryClipChangedListener(listener)
            owner = view
            view.manager.addPrimaryClipChangedListener(listener)
            announce()
        } else if (!enabled && owner === view) {
            owner = null
            view.manager.removePrimaryClipChangedListener(listener)
        }
    }

    private fun announce() {
        val description = runCatching { owner?.manager?.primaryClipDescription }.getOrNull() ?: return
        if (description.hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN) ||
            description.hasMimeType(ClipDescription.MIMETYPE_TEXT_HTML)) {
            NativeBridge.nativeOnAndroidClipAvailable(description.timestamp, description.label?.toString() == LABEL)
        }
    }

    private fun bounded(text: CharSequence?): String? {
        if (text == null || text.length > LIMIT) return null
        return text.toString().takeIf { it.toByteArray().size <= LIMIT }
    }

    fun fetch(): String? {
        val view = owner ?: return null
        return read(view)?.takeIf { view === owner }
    }

    fun read(view: View): String? = runCatching {
        val clip = view.manager.primaryClip ?: return null
        if (clip.itemCount == 0) null else bounded(clip.getItemAt(0).text)
    }.getOrNull()

    fun mirror(text: String) {
        val view = owner ?: return
        view.post { if (view === owner) copy(view, text, LABEL) }
    }

    fun copy(view: View, text: String, label: String = "Bash") {
        if (!view.hasWindowFocus()) return
        val value = bounded(text) ?: return
        runCatching { view.manager.setPrimaryClip(ClipData.newPlainText(label, value)) }
    }
}
