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

    @Test fun channelComesFromTheSelectedCabinetNotBuildNumber() {
        media("Downloads/Office/Office")
        val source = OfficeMedia.find(temp.root).single()
        assertEquals("D:\\Downloads\\Office\\Office\\Data\\v64_$version.cab", source.versionCabinet)
        fun descriptor(root: String) = """<Version><Available Build="$version" I640Version="$version" />
            <DeliveryMechanism FFNRoot="$root" /></Version>"""
        val ltsc = descriptor("7983BAC0-E531-40CF-BE00-FD24FE66619C")
        val current = descriptor("492350f6-3a01-4f97-b9c0-c7c6ddf67d60")
        assertEquals(OfficeChannel.LTSC_2024, OfficeChannel.fromDescriptor(ltsc, version))
        assertEquals(OfficeChannel.CURRENT, OfficeChannel.fromDescriptor(current, version))
        assertNull(OfficeChannel.fromDescriptor(ltsc, "16.0.20729.20116"))
        assertNull(OfficeChannel.fromDescriptor(ltsc + current, version))
        assertNull(OfficeChannel.fromDescriptor(descriptor("unknown"), version))
        assertNull(OfficeChannel.fromDescriptor("", version))
        for (edition in OfficeEdition.entries) {
            assertEquals(edition.ltsc2024, runCatching { OfficeChannel.LTSC_2024.checkProduct(edition) }.isSuccess)
            assertEquals(edition == OfficeEdition.ENTERPRISE || edition == OfficeEdition.FAMILY,
                runCatching { OfficeChannel.CURRENT.checkProduct(edition) }.isSuccess)
        }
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
