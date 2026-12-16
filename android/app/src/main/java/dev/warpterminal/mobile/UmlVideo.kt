package dev.warpterminal.mobile

import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.viewinterop.AndroidView
import androidx.compose.ui.window.Dialog
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/** Only the codec thread waits. A destroyed surface always ends its stream. */
internal class UmlVideo(val aspect: Float, private val interrupt: () -> Unit) {
    private val ready = CountDownLatch(1)
    @Volatile private var surface: Surface? = null
    @Volatile var parent: android.view.SurfaceControl? = null
    @Volatile var bounds = 0 to 0
        private set
    @Volatile var cancelled = false
        private set

    fun awaitSurface(): Surface {
        check(ready.await(5, TimeUnit.SECONDS) && !cancelled)
        return checkNotNull(surface).also { check(it.isValid) }
    }

    fun cancel() {
        if (cancelled) return
        cancelled = true
        ready.countDown()
        interrupt()
    }

    val callback = object : SurfaceHolder.Callback {
        override fun surfaceCreated(holder: SurfaceHolder) {
            surface = holder.surface
        }
        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
            bounds = width to height
            ready.countDown()
        }
        override fun surfaceDestroyed(holder: SurfaceHolder) = cancel()
    }
}

internal class UmlVideoPlayer {
    var active by mutableStateOf<UmlVideo?>(null)
}

@Composable
internal fun UmlVideoDialog(player: UmlVideoPlayer) {
    val video = player.active ?: return
    key(video) {
        DisposableEffect(video) { onDispose { video.cancel() } }
        Dialog(onDismissRequest = video::cancel) {
            Column(Modifier.background(Color.Black)) {
                AndroidView(factory = { context -> SurfaceView(context).apply {
                    holder.addCallback(object : SurfaceHolder.Callback by video.callback {
                        override fun surfaceCreated(holder: SurfaceHolder) {
                            video.parent = surfaceControl
                            video.callback.surfaceCreated(holder)
                        }
                    })
                    keepScreenOn = true
                } }, modifier = Modifier.fillMaxWidth().aspectRatio(video.aspect))
                TextButton(onClick = video::cancel) { Text("停止播放", color = Color.White) }
            }
        }
    }
}
