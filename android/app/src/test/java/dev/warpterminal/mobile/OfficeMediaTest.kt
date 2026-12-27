package dev.warpterminal.mobile

import java.io.File
import java.nio.file.Files
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class OfficeMediaTest {
    @get:Rule val temp = TemporaryFolder()
    private val version = "16.0.17932.20884"

    private fun media(path: String): File {
        val folder = File(temp.root, path)
        val data = File(folder, "Data")
        val dir = File(data, version).apply { mkdirs() }
        File(folder, "Setup.exe").writeText("odt")
        File(data, "v64.cab").writeText("cab")
        File(data, "v64_$version.cab").writeText("cab")
        for (name in listOf("i640.cab", "s640.cab", "s642052.cab", "stream.x64.x-none.dat", "stream.x64.zh-cn.dat")) {
            File(dir, name).writeText("data")
        }
        return dir
    }

    @Test fun nestedOfficeDirectoryUsesParentAsSource() {
        val dir = media("Downloads/Office/Office")
        File(dir, "s641033.cab").writeText("cab")
        File(dir, "stream.x64.en-us.dat").writeText("data")
        val source = OfficeMedia.find(temp.root).single()
        assertEquals("D:\\Downloads\\Office\\Office\\Setup.exe", source.setupPath)
        assertEquals(listOf("zh-cn", "en-us"), source.languages)
        val xml = source.configuration(OfficeSelection(source.setupPath, source.sourcePath, version, "zh-cn", OfficeEdition.PRO_2024))
        val doc = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(xml.byteInputStream())
        val add = doc.getElementsByTagName("Add").item(0).attributes
        assertEquals("D:\\Downloads\\Office", add.getNamedItem("SourcePath").nodeValue)
        assertEquals("PerpetualVL2024", add.getNamedItem("Channel").nodeValue)
        assertEquals(version, add.getNamedItem("Version").nodeValue)
        assertEquals("ProPlus2024Volume", doc.getElementsByTagName("Product").item(0).attributes.getNamedItem("ID").nodeValue)
        assertFalse(xml.contains("AcceptEULA"))
        assertFalse(xml.contains("PIDKEY"))
    }

    @Test fun flatDirectoryAndAdjacentSetupAreRecognized() {
        val dir = media("Downloads/office")
        assertTrue(File(temp.root, "Downloads/office/Setup.exe").renameTo(File(temp.root, "Downloads/setup.exe")))
        val source = OfficeMedia.find(temp.root).single()
        assertEquals("D:\\Downloads", source.sourcePath)
        assertEquals("D:\\Downloads\\setup.exe", source.setupPath)
        assertTrue(runCatching { source.configuration(OfficeSelection(source.setupPath, source.sourcePath, version, "en-us", OfficeEdition.FAMILY)) }.isFailure)
        File(dir, "stream.x64.x-none.dat").writeText("")
        assertTrue(OfficeMedia.find(temp.root).isEmpty())
    }

    @Test fun cannotSwitchToAnotherSourceWithTheSameVersion() {
        media("Downloads/Office")
        media("Downloads/Office/Office")
        val sources = OfficeMedia.find(temp.root)
        assertEquals(2, sources.size)
        val selected = sources.last()
        val choice = OfficeSelection(selected.setupPath, selected.sourcePath, version, "zh-cn", OfficeEdition.PRO_2024)
        assertSame(selected, sources.single { it.matches(choice) })
        assertTrue(selected.setup.delete())
        assertFalse(OfficeMedia.find(temp.root).any { it.matches(choice) })
    }

    @Test fun ignoreSymlinksAndUnrelatedPrograms() {
        val folder = media("Downloads/Office").parentFile!!.parentFile!!
        val setup = File(folder, "Setup.exe")
        val other = File(folder, "another.exe")
        assertTrue(setup.renameTo(other))
        Files.createSymbolicLink(setup.toPath(), other.toPath())
        assertTrue(OfficeMedia.find(temp.root).isEmpty())
    }
}
