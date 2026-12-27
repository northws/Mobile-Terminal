package dev.warpterminal.mobile

import android.os.Build
import android.view.MotionEvent

internal fun MotionEvent.isTouchpadScroll() = Build.VERSION.SDK_INT >= 34 &&
    classification == MotionEvent.CLASSIFICATION_TWO_FINGER_SWIPE && actionMasked != MotionEvent.ACTION_SCROLL

internal fun MotionEvent.totalAxis(axis: Int): Float {
    var distance = getAxisValue(axis)
    for (index in 0 until historySize) distance += getHistoricalAxisValue(axis, index)
    return distance
}

// Keep fractions local to the receiving surface. Reversing direction must not
// consume the first movement of the new gesture to cancel old sub-detent input.
internal class WineWheel {
    private var vertical = 0f
    private var horizontal = 0f

    fun reset() {
        vertical = 0f
        horizontal = 0f
    }

    fun move(v: Float, h: Float, emit: (Float, Float) -> Unit) {
        if (!v.isFinite() || !h.isFinite()) return
        vertical = if (vertical * v < 0f) v else vertical + v
        horizontal = if (horizontal * h < 0f) h else horizontal + h
        val y = vertical.toInt()
        val x = horizontal.toInt()
        vertical -= y
        horizontal -= x
        if (y != 0 || x != 0) emit(y.coerceIn(-32, 32).toFloat(), x.coerceIn(-32, 32).toFloat())
    }
}
