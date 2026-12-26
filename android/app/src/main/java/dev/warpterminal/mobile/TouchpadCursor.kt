package dev.warpterminal.mobile

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorFilter
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PixelFormat
import android.graphics.drawable.Drawable
import android.view.View
import kotlin.math.roundToInt

internal class TouchpadCursor(private val view: View) : Drawable() {
    private val density = view.resources.displayMetrics.density
    private val arrow = Path().apply {
        moveTo(1f, 1f)
        lineTo(1f, 18f)
        lineTo(5.5f, 14f)
        lineTo(9f, 21f)
        lineTo(12f, 19.5f)
        lineTo(8.5f, 12.5f)
        lineTo(15f, 12.5f)
        close()
    }
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { strokeWidth = 1.5f }
    private var visible = false
    var positionX = Float.NaN
        private set
    var positionY = Float.NaN
        private set

    fun move(dx: Float, dy: Float) {
        val startX = if (positionX.isNaN()) view.width / 2f else positionX
        val startY = if (positionY.isNaN()) view.height / 2f else positionY
        positionX = (startX + dx).coerceIn(0f, (view.width - 1).coerceAtLeast(0).toFloat())
        positionY = (startY + dy).coerceIn(0f, (view.height - 1).coerceAtLeast(0).toFloat())
        val left = (positionX - density).roundToInt()
        val top = (positionY - density).roundToInt()
        setBounds(left, top, left + (18 * density).roundToInt(), top + (24 * density).roundToInt())
        if (!visible) view.overlay.add(this)
        visible = true
    }

    fun hide() {
        if (visible) view.overlay.remove(this)
        visible = false
    }

    override fun draw(canvas: Canvas) {
        canvas.save()
        canvas.translate(bounds.left.toFloat(), bounds.top.toFloat())
        canvas.scale(density, density)
        paint.color = Color.WHITE
        paint.style = Paint.Style.STROKE
        canvas.drawPath(arrow, paint)
        paint.color = Color.BLACK
        paint.style = Paint.Style.FILL
        canvas.drawPath(arrow, paint)
        canvas.restore()
    }

    override fun setAlpha(alpha: Int) { paint.alpha = alpha }
    override fun setColorFilter(filter: ColorFilter?) { paint.colorFilter = filter }
    @Deprecated("Deprecated in Android")
    override fun getOpacity() = PixelFormat.TRANSLUCENT
}
