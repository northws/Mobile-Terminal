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
