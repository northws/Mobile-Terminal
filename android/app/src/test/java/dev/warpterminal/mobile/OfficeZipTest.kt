package dev.warpterminal.mobile

import java.io.ByteArrayOutputStream
import java.io.File
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class OfficeZipTest {
    @get:Rule val tmp = TemporaryFolder()
    private val version = "16.0.17932.20884"
    private val files = listOf("Office/setup.exe", "Office/Data/v64.cab", "Office/Data/v64_$version.cab") +
        listOf("i640.cab", "s640.cab", "stream.x64.x-none.dat", "s642052.cab", "stream.x64.zh-cn.dat",
            "s641033.cab", "stream.x64.en-us.dat").map { "Office/Data/$version/$it" }

    private fun zip(names: List<String>, large: Boolean = false) = ByteArrayOutputStream().apply {
        ZipOutputStream(this).use { out ->
            for (name in names) {
                out.putNextEntry(ZipEntry(name))
                out.write(1)
                if (large) repeat(17) { out.write(ByteArray(1024 * 1024)) }
                out.closeEntry()
            }
        }
    }.toByteArray()

    @Test fun importsBothLanguagesWithoutOverwritingExistingFiles() = runBlocking {
        val home = tmp.newFolder("exchange")
        val old = File(home, "Downloads/Office/setup.exe").apply { parentFile!!.mkdirs(); writeText("keep") }
        assertEquals(version, OfficeZip.import(home, zip(files + "Office/other.exe").inputStream()) {})
        val media = OfficeMedia.find(home).single()
        assertEquals(listOf("zh-cn", "en-us"), media.languages)
        assertTrue(media.setupPath.startsWith("D:\\Downloads\\Office-ZIP-"))
        assertEquals(media.sourcePath + "\\Office\\setup.exe", media.setupPath)
        assertEquals("keep", old.readText())
        assertFalse(File(media.setup.parentFile, "other.exe").exists())
    }

    @Test fun importsCurrentChannelCatalogsAndArm64xFiles() = runBlocking {
        val home = tmp.newFolder("exchange")
        val extra = listOf("i640.cab.cat", "stream.x64.x-none.dat.cat", "stream.x64.zh-cn.dat.cat", "sa640.cab",
            "stream.x64.x-none.arm64x.dat", "stream.x64.x-none.arm64x.dat.cat")
        val archive = zip(files + extra.map { "Office/Data/$version/$it" })
        OfficeZip.import(home, archive.inputStream()) {}
        val folder = OfficeMedia.find(home).single().setup.parentFile!!
        extra.forEach { assertTrue(it, File(folder, "Data/$version/$it").isFile) }
    }

    @Test fun corruptIncompleteAndCancelledImportsDoNotPublishAndCanRetry() = runBlocking {
        val home = tmp.newFolder("exchange")
        val corrupt = zip(files).apply { this[30 + files.first().length] = 0 }
        for (data in listOf(corrupt, zip(files.drop(1)), zip(files + "../outside"), zip(files + "Office/SETUP.EXE"))) {
            assertTrue(runCatching { OfficeZip.import(home, data.inputStream()) {} }.isFailure)
            assertTrue(OfficeMedia.find(home).isEmpty())
        }
        val aborted = runCatching {
            OfficeZip.import(home, zip(files.take(1), true).inputStream()) { throw CancellationException() }
        }
        assertTrue(aborted.exceptionOrNull() is CancellationException)
        assertFalse(File(tmp.root, "office-zip.tmp").exists())
        assertEquals(version, OfficeZip.import(home, zip(files.map { "Office/$it" }).inputStream()) {})
    }
}
