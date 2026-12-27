package dev.warpterminal.mobile

import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.ByteArrayOutputStream
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

class WineAddonUnitTest {
    @get:Rule val temp = TemporaryFolder()

    @Test fun aliasesPreserveUserChoicesAndAreIdempotent() {
        val original = """[Software\\Wine\\Fonts\\Replacements] 123
"simsun"="Custom Font"
[Software\\Other]
"Gulim"="Other"
"""
        val entries = listOf("SimSun\tSource Han Sans SC", "宋体\tSource Han Sans SC", "Gulim\tSource Han Sans K")
        val updated = wineFontRegistry(original, entries)
        assertTrue(updated.startsWith(original))
        assertTrue(updated.contains("\"\\x5b8b\\x4f53\"=\"Source Han Sans SC\""))
        assertTrue(updated.contains("\"Gulim\"=\"Source Han Sans K\""))
        assertFalse(updated.contains("\"SimSun\"="))
        assertEquals(updated, wineFontRegistry(updated, entries))
    }

    @Test fun enableMonoGeckoAndKeepOtherOverrides() {
        for (display in WineDisplay.entries) {
            val env = WineProfile(display = display, renderer = WineRenderer.DXVK).environment(listOf("dsound"))
            val overrides = env.getValue("WINEDLLOVERRIDES")
            assertTrue("dsound=n,b" in overrides && "dxgi=n" in overrides && "winemenubuilder.exe=" in overrides)
            assertFalse("mscoree" in overrides || "mshtml" in overrides)
        }
    }

    @Test fun packagesHaveDistinctNamesAndDoNotManageGraphicsDrivers() {
        val catalog = WineAddon.entries
        assertEquals(12, catalog.map { it.verb }.toSet().size)
        val assets = catalog.mapNotNull { it.asset }
        assertEquals(9, assets.map { it.name }.toSet().size)
        assertTrue(assets.all { it.bytes > 0 && it.path == "wincomponents/${it.name}" })
        assertTrue(catalog.none { it.verb in listOf("dxvk", "vkd3d") })
    }

    @Test fun rejectAdditionalZipPathsBeforeWriting() = runBlocking {
        val out = ByteArrayOutputStream()
        ZipOutputStream(out).use {
            it.putNextEntry(ZipEntry("../extra"))
            it.write(1)
            it.closeEntry()
        }
        val dir = temp.newFolder()
        val bad = runCatching { WineAddon.VCRUN2005.asset!!.importAddon(out.toByteArray().inputStream(), dir) {} }
        assertTrue(bad.exceptionOrNull() is IllegalArgumentException)
        assertTrue(dir.listFiles()!!.isEmpty())
    }
}
