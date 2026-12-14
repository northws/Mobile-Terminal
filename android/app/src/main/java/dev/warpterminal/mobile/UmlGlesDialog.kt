package dev.warpterminal.mobile

import android.graphics.Bitmap
import android.graphics.Color
import android.opengl.GLES20
import android.opengl.GLSurfaceView
import android.os.Handler
import android.os.Looper
import android.view.PixelCopy
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import java.nio.ByteBuffer
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10

// A guest-requested, fixed EGL scene. This does not expose a general-purpose guest GL driver.
@Composable
internal fun UmlGlesDialog(finish: (Boolean) -> Unit) {
    var result by remember { mutableStateOf<Pair<Boolean, String>?>(null) }
    AlertDialog(
        onDismissRequest = { finish(result?.first == true) },
        title = { Text("UML · EGL / GLES") },
        text = {
            Column {
                AndroidView(factory = { context ->
                    GLSurfaceView(context).apply {
                        setEGLContextClientVersion(2)
                        setEGLConfigChooser(8, 8, 8, 8, 0, 0)
                        setRenderer(RgbRenderer(this) { pass, text -> result = pass to text })
                        renderMode = GLSurfaceView.RENDERMODE_WHEN_DIRTY
                    }
                }, modifier = Modifier.fillMaxWidth().height(140.dp))
                Text(result?.second ?: "正在核对渲染器和表面像素…")
            }
        },
        confirmButton = {
            TextButton(onClick = { finish(result?.first == true) }) { Text("返回控制台") }
        },
    )
}

private class RgbRenderer(
    private val view: GLSurfaceView,
    private val report: (Boolean, String) -> Unit,
) : GLSurfaceView.Renderer {
    private var width = 0
    private var height = 0
    override fun onSurfaceCreated(gl: GL10, config: EGLConfig) = Unit
    override fun onSurfaceChanged(gl: GL10, w: Int, h: Int) {
        width = w
        height = h
        GLES20.glViewport(0, 0, w, h)
    }

    override fun onDrawFrame(gl: GL10) {
        val vendor = GLES20.glGetString(GLES20.GL_VENDOR).orEmpty()
        val renderer = GLES20.glGetString(GLES20.GL_RENDERER).orEmpty()
        val colors = intArrayOf(Color.RED, Color.GREEN, Color.BLUE)
        val pixel = ByteBuffer.allocateDirect(4)
        var correct = width >= 3 && height > 0
        GLES20.glEnable(GLES20.GL_SCISSOR_TEST)
        for ((i, color) in colors.withIndex()) {
            val left = width * i / 3
            val right = width * (i + 1) / 3
            GLES20.glScissor(left, 0, right - left, height)
            GLES20.glClearColor(Color.red(color) / 255f, Color.green(color) / 255f, Color.blue(color) / 255f, 1f)
            GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT)
            GLES20.glReadPixels((left + right) / 2, height / 2, 1, 1, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, pixel)
            correct = correct && Color.rgb(pixel.get(0).toInt() and 255, pixel.get(1).toInt() and 255,
                pixel.get(2).toInt() and 255) == color
        }
        GLES20.glDisable(GLES20.GL_SCISSOR_TEST)
        val readback = correct && GLES20.glGetError() == GLES20.GL_NO_ERROR
        val hardware = vendor.contains("Qualcomm", true) && renderer.contains("Adreno", true)
        // PixelCopy reads the queued Android Surface buffer, independent of GL's back buffer.
        view.postDelayed({
            if (!view.isAttachedToWindow) return@postDelayed
            val bitmap = Bitmap.createBitmap(90, 30, Bitmap.Config.ARGB_8888)
            try {
                PixelCopy.request(view, bitmap, { status ->
                    val surface = status == PixelCopy.SUCCESS && colors.indices.all {
                        bitmap.getPixel(it * 30 + 15, 15) == colors[it]
                    }
                    bitmap.recycle()
                    val passed = hardware && readback && surface
                    val label = if (passed) "Adreno 检测通过" else "Adreno 检测未通过"
                    report(passed, "$label\n$vendor · $renderer\nGL 回读 $readback · 表面回读 $surface")
                }, Handler(Looper.getMainLooper()))
            } catch (_: IllegalArgumentException) {
                bitmap.recycle()
                report(false, "$vendor · $renderer\n无法读取 Android 表面")
            }
        }, 200)
    }
}
