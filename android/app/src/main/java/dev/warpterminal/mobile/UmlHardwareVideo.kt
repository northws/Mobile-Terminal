package dev.warpterminal.mobile

import android.graphics.ImageFormat
import android.hardware.HardwareBuffer
import android.media.ImageReader
import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import android.view.SurfaceControl
import androidx.annotation.RequiresApi
import java.io.Closeable
import java.util.concurrent.Executors
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

/** Kept free of API 33 types so older devices can use the other UMV1 modes. */
internal interface UmlVideoOutput : Closeable {
    val surface: android.view.Surface
    val committed: AtomicInteger
    fun present()
}

/** Own the decoder's PRIVATE images until SurfaceFlinger releases each buffer.
 * Only the two fences and the AHardwareBuffer handle cross the process boundary.
 */
@RequiresApi(33)
internal class UmlHardwareVideo(private val video: UmlVideo, private val w: Int, private val h: Int) : UmlVideoOutput {
    private val layer = SurfaceControl.Builder().setName("UML-AVC")
        .setParent(checkNotNull(video.parent)).setOpaque(true).build()
    private val reader = try {
        ImageReader.newInstance(w, h, ImageFormat.PRIVATE, 5,
            HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE or HardwareBuffer.USAGE_COMPOSER_OVERLAY)
    } catch (error: Exception) {
        layer.release()
        throw error
    }
    override val surface get() = reader.surface
    override val committed = AtomicInteger()
    private val released = Semaphore(0)
    private val available = Semaphore(0)
    private var submitted = 0
    private var previousCrop: android.graphics.Rect? = null
    private var previousBounds: Pair<Int, Int>? = null
    private var previousSpace: Int? = null

    init {
        reader.setOnImageAvailableListener({ available.release() }, notifications)
    }

    // Called only by the media worker after releaseOutputBuffer(..., true).
    override fun present() {
        val until = SystemClock.elapsedRealtime() + 1500
        while (!available.tryAcquire(50, TimeUnit.MILLISECONDS)) {
            check(!video.cancelled && SystemClock.elapsedRealtime() < until)
        }
        val frame = checkNotNull(reader.acquireNextImage())
        var queued = false
        try {
            val crop = frame.cropRect
            check(crop.width() == w && crop.height() == h && !video.cancelled)
            val bounds = video.bounds
            val sx = bounds.first.toFloat() / w
            val sy = bounds.second.toFloat() / h
            check(sx > 0 && sy > 0)
            checkNotNull(frame.hardwareBuffer).use { buffer ->
                frame.fence.use { acquire ->
                    SurfaceControl.Transaction().use { tx ->
                        tx.setBuffer(layer, buffer, acquire) { fence ->
                            // Never wait for a display fence on a binder or UI thread.
                            retire.execute {
                                try { fence?.use { if (it.isValid) it.awaitForever() } }
                                finally { frame.close(); released.release() }
                            }
                        }
                        val space = frame.dataSpace
                        if (previousCrop != crop || previousBounds != bounds) {
                            tx.setCrop(layer, crop).setScale(layer, sx, sy)
                                .setPosition(layer, -crop.left * sx, -crop.top * sy)
                        }
                        if (previousSpace != space) tx.setDataSpace(layer, space)
                        if (submitted == 0) tx.setLayer(layer, 1).setVisibility(layer, true)
                        tx.addTransactionCommittedListener(Runnable::run) { committed.incrementAndGet() }
                        tx.apply()
                        queued = true
                        previousCrop = crop
                        previousBounds = bounds
                        previousSpace = space
                        submitted++
                    }
                }
            }
        } finally {
            if (!queued) frame.close()
        }
    }

    override fun close() {
        try {
            SurfaceControl.Transaction().use {
                it.setBuffer(layer, null).reparent(layer, null).apply()
            }
        } finally {
            layer.release()
            if (!released.tryAcquire(submitted, 1500, TimeUnit.MILLISECONDS)) {
                android.util.Log.w("UmlMedia", "Delayed video buffer release")
            }
            reader.setOnImageAvailableListener(null, null)
            reader.close()
        }
    }

    companion object {
        private val notifications = Handler(HandlerThread("uml-avc-image").apply {
            isDaemon = true
            start()
        }.looper)
        private val retire = Executors.newSingleThreadExecutor { r -> Thread(r, "uml-avc-release").apply { isDaemon = true } }
    }
}
