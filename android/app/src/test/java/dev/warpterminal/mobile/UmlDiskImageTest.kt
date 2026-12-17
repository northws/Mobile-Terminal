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

    @Test fun mixedSparseRunsCrossReadBoundaryWithPartialWordAtEnd() {
        val boundary = 256 * 1024
        val bytes = ByteArray(boundary + 3 * 4096 + 5).apply {
            fill(37, boundary - 8192, boundary + 4096)
            this[lastIndex] = 9
        }
        val compressed = gzip(bytes)
        val target = File.createTempFile("uml-runs", ".ext4")
        try {
            UmlDiskImage.inflate(ByteArrayInputStream(compressed), target, sha256(compressed), bytes.size.toLong())
            assertArrayEquals(bytes, target.readBytes())
        } finally { target.delete() }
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

    @Test fun stagedExpansionSurvivesInterruptionAndNeverShrinks() {
        val disk = File.createTempFile("uml-grow", ".ext4")
        fun superblock(size: Int) = java.nio.ByteBuffer.allocate(1024)
            .order(java.nio.ByteOrder.LITTLE_ENDIAN).putShort(56, 0xef53.toShort())
            .putInt(24, 2).putInt(4, size * 262144).array()
        try {
            java.io.RandomAccessFile(disk, "rw").use { file ->
                file.setLength(16 * GIB)
                file.seek(1024)
                file.write(superblock(16))
                file.seek(16 * GIB - 1)
                file.write(42)
            }
            assertTrue(UmlDiskImage.prepareCapacity(disk, 19))
            assertTrue(disk.length() == 19 * GIB)
            assertTrue(UmlDiskImage.prepareCapacity(disk, 19))
            assertTrue(runCatching { UmlDiskImage.prepareCapacity(disk, 16) }.isFailure)
            assertTrue(disk.length() == 19 * GIB)
            java.io.RandomAccessFile(disk, "rw").use { file ->
                file.seek(16 * GIB - 1)
                assertTrue(file.read() == 42)
                file.seek(1024)
                file.write(superblock(19))
            }
            assertFalse(UmlDiskImage.prepareCapacity(disk, 19))
        } finally { disk.delete() }
    }

    @Test fun invalidTargetsOrHeadersDoNotChangeAnImage() {
        assertTrue(UmlDiskImage.capacity(16 * GIB - 1) == null)
        assertTrue(UmlDiskImage.capacity(17 * GIB + 1) == null)
        assertTrue(UmlDiskImage.capacity(256 * GIB) == 256)
        val disk = File.createTempFile("uml-invalid", ".ext4")
        try {
            java.io.RandomAccessFile(disk, "rw").use { it.setLength(16 * GIB) }
            for (size in listOf(1, 32, 257)) {
                assertTrue(runCatching { UmlDiskImage.prepareCapacity(disk, size) }.isFailure)
                assertTrue(disk.length() == 16 * GIB)
            }
        } finally { disk.delete() }
    }

    private fun gzip(bytes: ByteArray): ByteArray = ByteArrayOutputStream().also { output ->
        GZIPOutputStream(output).use { it.write(bytes) }
    }.toByteArray()

    private fun sha256(bytes: ByteArray) = MessageDigest.getInstance("SHA-256")
        .digest(bytes).joinToString("") { "%02x".format(it) }
}
