package dev.warpterminal.mobile

import java.io.ByteArrayOutputStream
import java.io.File
import java.security.MessageDigest
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class WineArchiveTest {
    @get:Rule val temp = TemporaryFolder()
    private val root = "root.tzst" to byteArrayOf(11, 12, 13)
    private val box = "box.tzst" to byteArrayOf(21, 22)
    private val archive = WineArchive(listOf(asset(root), asset(box, "box64/")))

    private fun asset(entry: Pair<String, ByteArray>, folder: String = "", size: Int = entry.second.size): WineAsset {
        val sha = MessageDigest.getInstance("SHA-256").digest(entry.second).joinToString("") { "%02x".format(it) }
        return WineAsset("$folder${entry.first},$size,$sha")
    }

    private fun zip(vararg entries: Pair<String, ByteArray>): ByteArray {
        val bytes = ByteArrayOutputStream()
        ZipOutputStream(bytes).use { out ->
            for ((name, content) in entries) {
                out.putNextEntry(ZipEntry(name))
                out.write(content)
                out.closeEntry()
            }
        }
        return bytes.toByteArray()
    }

    @Test fun importsInManifestOrderRegardlessOfZipOrder() = runBlocking {
        for (bytes in listOf(zip(root, box), zip(box, root))) {
            val folder = temp.newFolder()
            val progress = mutableListOf<Float>()
            val files = archive.receive(folder, bytes.inputStream()) { progress.add(it) }
            assertEquals(listOf(root.first, box.first), files.map { it.name })
            assertArrayEquals(root.second, files[0].readBytes())
            assertArrayEquals(box.second, files[1].readBytes())
            assertTrue(progress.zipWithNext().all { (a, b) -> a <= b })
            assertEquals(1f, progress.last(), 0f)
        }
    }

    @Test fun rejectsUnexpectedPathsWithoutWritingOutsideStaging() = runBlocking {
        val folder = temp.newFolder()
        val unexpected = "../outside.tzst" to byteArrayOf(99)
        val attempt = runCatching { archive.receive(folder, zip(root, box, unexpected).inputStream()) {} }
        assertTrue(attempt.exceptionOrNull() is IllegalArgumentException)
        assertFalse(File(temp.root, "outside.tzst").exists())
    }

    @Test fun rejectsDuplicatesEvenWhenAllRequiredPartsArePresent() = runBlocking {
        // ZipOutputStream forbids duplicate names. Rename the equal-length third entry in both headers.
        val bytes = zip(root, box, "copy.tzst" to root.second)
            .toString(Charsets.ISO_8859_1).replace("copy.tzst", root.first).toByteArray(Charsets.ISO_8859_1)
        val attempt = runCatching { archive.receive(temp.newFolder(), bytes.inputStream()) {} }
        assertTrue(attempt.exceptionOrNull() is IllegalArgumentException)
    }

    @Test fun rejectsMissingPartAndSameLengthCorruption() = runBlocking {
        val damaged = box.first to byteArrayOf(22, 21)
        for (bytes in listOf(zip(root), zip(root, damaged))) {
            val attempt = runCatching { archive.receive(temp.newFolder(), bytes.inputStream()) {} }
            assertTrue(attempt.exceptionOrNull() is IllegalArgumentException)
        }
    }

    @Test fun enforcesBothSizeBoundsEvenWithMatchingDigest() = runBlocking {
        for (size in listOf(root.second.size - 1, root.second.size + 1)) {
            val part = asset(root, size = size)
            val attempt = runCatching { part.copy(root.second.inputStream(), temp.newFolder()) {} }
            assertTrue(attempt.exceptionOrNull() is IllegalArgumentException)
        }
    }

    @Test fun interruptedMultiBufferCopyCanRetryInSameDirectory() = runBlocking {
        val folder = temp.newFolder()
        val large = root.first to ByteArray(300 * 1024) { it.toByte() }
        val runtime = WineArchive(listOf(asset(large), asset(box)))
        val bytes = zip(large, box)
        val attempt = runCatching {
            runtime.receive(folder, bytes.inputStream()) { throw CancellationException("interrupted") }
        }
        assertTrue(attempt.exceptionOrNull() is CancellationException)
        assertFalse(File(folder, box.first).exists())
        val files = runtime.receive(folder, bytes.inputStream()) {}
        assertArrayEquals(large.second, files.first().readBytes())
        assertArrayEquals(box.second, files.last().readBytes())
    }
}
