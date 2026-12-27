package dev.warpterminal.mobile

import java.io.File
import java.nio.file.Files
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class WineLibraryTest {
    @get:Rule val temp = TemporaryFolder()

    @Test fun numbersSurviveGapsAndLastRemoval() {
        val original = WineContainers(3, listOf(1, 2, 3), 2)
        val removed = original.remove(2)
        assertEquals(WineContainers(3, listOf(1, 3), 3), removed)
        assertTrue(runCatching { removed.remove(2) }.isFailure)
        assertEquals(listOf(1, 3, 4), removed.add().ids)
        val last = removed.remove(3)
        assertEquals(1, last.selected)
        assertEquals(WineContainers(4, listOf(4), 4), last.remove(1))
    }

    @Test fun caseSpacesUnicodeAndLegacyImports() {
        val c = temp.newFolder("C")
        val d = temp.newFolder("D")
        val files = WineFiles(c, d)
        val exe = File(c, "Program Files/测试 App/Run.EXE").apply { parentFile.mkdirs(); createNewFile() }
        File(exe.parentFile, "subdir").mkdir()
        File(exe.parentFile, "readme.txt").createNewFile()
        val legacy = File(d, "Downloads/Run.exe").apply { parentFile.mkdirs(); createNewFile() }
        val msi = File(d, "Downloads/setup.msi").apply { createNewFile() }
        val selected = files.executable("\"c:/program files/测试 App/run.exe\"")
        assertEquals(exe, selected.file)
        assertEquals("C:\\Program Files\\测试 App\\Run.EXE", selected.path)
        assertEquals(listOf(WineEntry("subdir", true), WineEntry("Run.EXE", false)), files.list("C:/Program Files/测试 App/"))
        assertEquals(legacy, files.executable(wineShortcutPath("Run.exe")).file)
        assertEquals(msi, files.executable(wineShortcutPath("setup.msi"), allowMsi = true).file)
        assertTrue(runCatching { files.executable("D:/Downloads/setup.msi") }.isFailure)
        exe.delete()
        assertTrue(runCatching { files.executable(selected.path) }.isFailure)
    }

    @Test fun rejectInvalidDrivesLinksAndDirectoryEscapes() {
        val c = temp.newFolder("C")
        val d = temp.newFolder("D")
        val files = WineFiles(c, d)
        val outside = temp.newFile("wrong.exe")
        File(c, "dir.exe").mkdir()
        Files.createSymbolicLink(File(d, "bad.exe").toPath(), outside.toPath())
        Files.createSymbolicLink(File(d, "bad").toPath(), temp.root.toPath())
        assertTrue(files.list("D:/").isEmpty())
        for (input in listOf("C:/../wrong.exe", "D:/bad.exe", "D:/bad/wrong.exe", "Z:/wrong.exe", "C:/dir.exe",
            "C:/no:stream.exe", "C:/test\n.exe", "C:wrong.exe", "//host/path.exe", "/wrong.exe", "")) {
            assertTrue(input, runCatching { files.executable(input) }.isFailure)
        }
    }
}
