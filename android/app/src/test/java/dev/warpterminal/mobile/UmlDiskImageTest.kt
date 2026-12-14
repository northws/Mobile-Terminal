package dev.warpterminal.mobile

import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.security.MessageDigest
import java.util.zip.GZIPOutputStream
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class UmlDiskImageTest {
    @Test
    fun streamsVerifiedGzipIntoSparseImageAndClearsOldData() {
        val bytes = ByteArray(256 * 1024).also {
            it[4096] = 0x45
            it[it.lastIndex] = 0x7f
        }
        val compressed = gzip(bytes)
        val target = File.createTempFile("uml-disk", ".ext4")
        try {
            target.writeBytes(ByteArray(bytes.size) { 0x33 })
            UmlDiskImage.inflate(ByteArrayInputStream(compressed), target, sha256(compressed), bytes.size.toLong())
            assertArrayEquals(bytes, target.readBytes())
            assertTrue(target.length() == bytes.size.toLong())
        } finally {
            target.delete()
        }
    }

    @Test
    fun checksumFailureDeletesStagedImage() {
        val compressed = gzip(byteArrayOf(1, 2, 3))
        val target = File.createTempFile("uml-disk", ".ext4")
        try {
            target.writeText("stale")
            runCatching {
                UmlDiskImage.inflate(ByteArrayInputStream(compressed), target, "0".repeat(64), 3)
            }.onSuccess { throw AssertionError("checksum mismatch was accepted") }
            assertFalse(target.exists())
        } finally {
            target.delete()
        }
    }

    @Test
    fun rejectsOversizedImagesAndDeletesPartialOutput() {
        val compressed = gzip(byteArrayOf(1, 2, 3, 4))
        val target = File.createTempFile("uml-disk", ".ext4")
        try {
            val result = runCatching {
                UmlDiskImage.inflate(ByteArrayInputStream(compressed), target, sha256(compressed), 3)
            }
            assertTrue(result.isFailure)
            assertFalse(target.exists())
        } finally {
            target.delete()
        }
    }

    @Test
    fun interruptedInflateCanRetryWithoutStaleBytes() {
        val bytes = ByteArray(512 * 1024).apply { this[15] = 42 }
        val compressed = gzip(bytes)
        val target = File.createTempFile("uml-interrupt", ".ext4")
        var iterations = 0
        try {
            val attempt = runCatching {
                UmlDiskImage.inflate(ByteArrayInputStream(compressed), target, sha256(compressed), bytes.size.toLong()) {
                    if (++iterations == 2) throw java.util.concurrent.CancellationException()
                }
            }
            assertTrue(attempt.exceptionOrNull() is java.util.concurrent.CancellationException)
            assertFalse(target.exists())
            UmlDiskImage.inflate(ByteArrayInputStream(compressed), target, sha256(compressed), bytes.size.toLong())
            assertArrayEquals(bytes, target.readBytes())
        } finally {
            target.delete()
        }
    }

    private fun gzip(bytes: ByteArray): ByteArray = ByteArrayOutputStream().also { output ->
        GZIPOutputStream(output).use { it.write(bytes) }
    }.toByteArray()

    private fun sha256(bytes: ByteArray) = MessageDigest.getInstance("SHA-256")
        .digest(bytes).joinToString("") { "%02x".format(it) }
}
