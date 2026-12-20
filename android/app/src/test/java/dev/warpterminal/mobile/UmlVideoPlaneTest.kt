package dev.warpterminal.mobile

import java.nio.ByteBuffer
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test

class UmlVideoPlaneTest {
    @Test fun interleavesCroppedChromaWithoutTrailingPadding() {
        val blue = ByteBuffer.wrap(byteArrayOf(0, 1, 0, 3, 0, 0, 5, 0, 7))
        val red = ByteBuffer.wrap(byteArrayOf(2, 4, 0, 6, 8))
        for (scratch in listOf(0, 8)) {
            val output = ByteArray(9)
            copyUmlChroma(blue, 1, 5, 2, red, 0, 3, 1, 2, 2, output, 1, ByteArray(scratch))
            assertArrayEquals(ByteArray(9) { it.toByte() }, output)
            assertEquals(0, blue.position())
            assertEquals(0, red.position())
        }
    }

    @Test fun croppedPlanesWithNoTrailingPadding() {
        for (stride in listOf(1, 2, 3)) for (padding in listOf(0, 7)) {
            val row = 4 * stride + padding
            val size = 5 + 2 * row + 3 * stride + 1
            val src = ByteBuffer.allocateDirect(size)
            for (i in 0 until size) src.put(i, i.toByte())
            src.position(3)
            val expected = ByteArray(16) { (-1).toByte() }
            for (y in 0..2) for (x in 0..3) expected[2 + 4 * y + x] = (5 + y * row + x * stride).toByte()
            for (scratch in listOf(0, 32)) {
                val out = ByteArray(16) { (-1).toByte() }
                copyUmlPlane(src, 5, row, stride, 4, 3, out, 2, ByteArray(scratch))
                assertArrayEquals(expected, out)
                assertEquals(3, src.position())
            }
        }
    }

    @Test(expected = IllegalArgumentException::class) fun rejectShortPlane() {
        copyUmlPlane(ByteBuffer.allocateDirect(6), 0, 4, 2, 2, 2, ByteArray(4), 0, ByteArray(4))
    }
}
