package dev.warpterminal.mobile

import java.io.File
import java.nio.file.Files
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class WineOfficeFontsTest {
    @get:Rule val temp = TemporaryFolder()
    private val key = """[Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts]"""

    @Test fun registersExistingFacesOnceWithoutReplacingOverrides() {
        val prefix = temp.newFolder("home", ".wine")
        val fonts = File(prefix, "drive_c/windows/Fonts").apply { mkdirs() }
        for (name in listOf("arial.ttf", "times.ttf", "timesbd.ttf", "trebucit.ttf", "georgiaz.ttf", "custom.ttf")) {
            File(fonts, name).writeText("font")
        }
        val original = """${key.lowercase()} 123
"ARIAL (TrueType)"="private.ttf"
[Software\\Other]
"Times New Roman (TrueType)"="other.ttf"
""".replace("\n", "\r\n")
        val registry = File(prefix, "system.reg").apply { writeText(original) }
        WineOfficeFonts.register(temp.root)
        val result = registry.readText()
        assertTrue(result.startsWith(original))
        assertFalse(result.contains("=\"arial.ttf\""))
        assertTrue(result.contains("\"Times New Roman (TrueType)\"=\"times.ttf\""))
        assertTrue(result.contains("\"Times New Roman Bold (TrueType)\"=\"timesbd.ttf\""))
        assertTrue(result.contains("\"Trebuchet MS Italic (TrueType)\"=\"trebucit.ttf\""))
        assertTrue(result.contains("\"Georgia Bold Italic (TrueType)\"=\"georgiaz.ttf\""))
        assertFalse(result.contains("custom.ttf") || result.contains("cour.ttf"))
        WineOfficeFonts.register(temp.root)
        assertEquals(result, registry.readText())
    }

    @Test fun skipsMissingOrRedirectedRegistry() {
        val prefix = temp.newFolder("home", ".wine")
        val fonts = File(prefix, "drive_c/windows/Fonts").apply { mkdirs() }
        File(fonts, "times.ttf").writeText("font")
        val registry = File(prefix, "system.reg")
        WineOfficeFonts.register(temp.root)
        assertFalse(registry.exists())
        val other = temp.newFile("other.reg").apply { writeText("untouched") }
        Files.createSymbolicLink(registry.toPath(), other.toPath())
        WineOfficeFonts.register(temp.root)
        assertTrue(Files.isSymbolicLink(registry.toPath()))
        assertEquals("untouched", other.readText())
    }

    @Test fun ignoresEmptyFilesAndSymlinks() {
        val dir = temp.newFolder("Fonts")
        val outside = temp.newFile("private.ttf").apply { writeText("other") }
        File(dir, "arial.ttf").createNewFile()
        Files.createSymbolicLink(File(dir, "times.ttf").toPath(), outside.toPath())
        assertEquals("", WineOfficeFonts.additions(emptySequence(), dir))
    }
}
