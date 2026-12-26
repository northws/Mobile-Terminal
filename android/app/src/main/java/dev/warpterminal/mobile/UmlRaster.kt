package dev.warpterminal.mobile

import kotlin.math.ceil
import kotlin.math.roundToInt

internal fun umlRasterScale(density: Float, multiWindow: Boolean, width: Int, height: Int,
    maxWidth: Int, maxHeight: Int): Int {
    if (!multiWindow || !density.isFinite() || density !in 2.01f..6f ||
        width !in 1 until maxWidth || height !in 1 until maxHeight) return 0
    if (width >= maxWidth * 0.97f || height >= maxHeight * 0.97f) return 0
    val preferred = (density * 0.8f).roundToInt().coerceAtLeast(2)
    return if (preferred < ceil(density)) preferred else 0
}
