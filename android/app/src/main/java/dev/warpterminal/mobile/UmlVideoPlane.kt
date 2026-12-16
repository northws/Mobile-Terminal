package dev.warpterminal.mobile

import java.nio.ByteBuffer

// Copy only the visible samples. A codec may omit padding and the last
// companion byte from the end of a YUV_420_888 plane's direct buffer.
internal fun copyUmlPlane(source: ByteBuffer, start: Int, rowStride: Int, pixelStride: Int,
                          width: Int, height: Int, output: ByteArray, offset: Int, scratch: ByteArray) {
    require(start >= 0 && width > 0 && height > 0 && pixelStride > 0)
    val span = (width - 1L) * pixelStride + 1
    require(rowStride >= span && start + (height - 1L) * rowStride + span <= source.limit())
    require(offset >= 0 && offset + width.toLong() * height <= output.size)
    val plane = source.duplicate()
    if (pixelStride == 1 && rowStride == width) {
        plane.position(start)
        plane.get(output, offset, width * height)
        return
    }
    var dest = offset
    for (row in 0 until height) {
        plane.position(start + row * rowStride)
        if (pixelStride == 1) {
            plane.get(output, dest, width)
        } else if (span <= scratch.size) {
            plane.get(scratch, 0, span.toInt())
            for (x in 0 until width) output[dest + x] = scratch[x * pixelStride]
        } else {
            val base = plane.position()
            for (x in 0 until width) output[dest + x] = plane.get(base + x * pixelStride)
        }
        dest += width
    }
}
