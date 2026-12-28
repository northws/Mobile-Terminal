package dev.warpterminal.mobile

import java.io.File
import java.nio.file.Files
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class WineOfficeRegistryTest {
    @get:Rule val temp = TemporaryFolder()
    private val key = """[Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts]"""

    @Test fun suppliesCjkFallbacksWithoutReplacingCustomAliases() {
        val original = """[Software\\Wine\\Fonts\\Replacements]
"noto sans cjk sc"="Custom Font"
"""
        val result = wineFontRegistry(original, WineOfficeRegistry.fallbackAliases)
        assertTrue(result.startsWith(original))
        assertFalse(result.contains("\"Noto Sans CJK SC\"="))
        assertTrue(result.contains("\"Noto Sans CJK JP\"=\"Source Han Sans\""))
        assertTrue(result.contains("\"Noto Sans CJK TC\"=\"Source Han Sans TC\""))
        assertTrue(result.contains("\"Noto Sans CJK KR\"=\"Source Han Sans K\""))
        assertEquals(result, wineFontRegistry(result, WineOfficeRegistry.fallbackAliases))
    }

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
        WineOfficeRegistry.register(temp.root)
        val result = registry.readText()
        assertTrue(result.startsWith(original))
        assertFalse(result.contains("=\"arial.ttf\""))
        assertTrue(result.contains("\"Times New Roman (TrueType)\"=\"times.ttf\""))
        assertTrue(result.contains("\"Times New Roman Bold (TrueType)\"=\"timesbd.ttf\""))
        assertTrue(result.contains("\"Trebuchet MS Italic (TrueType)\"=\"trebucit.ttf\""))
        assertTrue(result.contains("\"Georgia Bold Italic (TrueType)\"=\"georgiaz.ttf\""))
        assertFalse(result.contains("custom.ttf") || result.contains("cour.ttf"))
        WineOfficeRegistry.register(temp.root)
        assertEquals(result, registry.readText())
    }

    @Test fun skipsMissingOrRedirectedRegistry() {
        val prefix = temp.newFolder("home", ".wine")
        val fonts = File(prefix, "drive_c/windows/Fonts").apply { mkdirs() }
        File(fonts, "times.ttf").writeText("font")
        val registry = File(prefix, "system.reg")
        WineOfficeRegistry.register(temp.root)
        assertFalse(registry.exists())
        val other = temp.newFile("other.reg").apply { writeText("untouched") }
        Files.createSymbolicLink(registry.toPath(), other.toPath())
        WineOfficeRegistry.register(temp.root)
        assertTrue(Files.isSymbolicLink(registry.toPath()))
        assertEquals("untouched", other.readText())
    }

    @Test fun ignoresEmptyFilesAndSymlinks() {
        val prefix = temp.newFolder("home", ".wine")
        val dir = File(prefix, "drive_c/windows/Fonts").apply { mkdirs() }
        val registry = File(prefix, "system.reg").apply { writeText("original") }
        val outside = temp.newFile("private.ttf").apply { writeText("other") }
        File(dir, "arial.ttf").createNewFile()
        Files.createSymbolicLink(File(dir, "times.ttf").toPath(), outside.toPath())
        WineOfficeRegistry.register(temp.root)
        assertEquals("original", registry.readText())
    }

    @Test fun backfillsOnlyMissingFactoriesForTheAvailableArchitectures() {
        val prefix = temp.newFolder("home", ".wine")
        val native = File(prefix, "drive_c/windows/system32").apply { mkdirs() }
        val wow = File(native.parentFile, "syswow64").apply { mkdir() }
        File(native, "twinapi.appcore.dll").writeText("dll")
        File(wow, "wintypes.dll").writeText("dll")
        Files.createSymbolicLink(File(wow, "twinapi.appcore.dll").toPath(), File(native, "twinapi.appcore.dll").toPath())
        val base = """\\Microsoft\\WindowsRuntime\\ActivatableClassId\\Windows."""
        val original = """[Software${base}System.Profile.RetailInfo] 123
"DLLPATH"="custom.dll"
[Software${base}UI.ViewManagement.ApplicationView]
"Other"="keep"
"""
        val registry = File(prefix, "system.reg").apply { writeText(original) }
        WineOfficeRegistry.register(temp.root)
        val result = registry.readText()
        assertTrue(result.startsWith(original))
        val added = result.removePrefix(original)
        assertFalse(added.contains("RetailInfo"))
        assertTrue(added.contains("[Software${base}UI.ViewManagement.ApplicationView]"))
        assertTrue(added.contains("[Software${base}ApplicationModel.DataTransfer.DataTransferManager]"))
        assertTrue(added.contains("[Software${base}ApplicationModel.Core.CoreApplication]"))
        assertTrue(added.contains("""[Software\\Wow6432Node${base}Foundation.Collections.PropertySet]"""))
        assertEquals(3, added.lines().count { it == """"DllPath"="C:\\windows\\system32\\twinapi.appcore.dll"""" })
        assertEquals(1, added.lines().count { it == """"DllPath"="C:\\windows\\system32\\wintypes.dll"""" })
        WineOfficeRegistry.register(temp.root)
        assertEquals(result, registry.readText())
    }
}
