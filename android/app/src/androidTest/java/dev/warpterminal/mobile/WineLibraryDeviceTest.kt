package dev.warpterminal.mobile

import android.content.Intent
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.nio.file.Files
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class WineLibraryDeviceTest {
    @Test fun shortcutsAndRetirement(): Unit = runBlocking {
        assumeTrue(InstrumentationRegistry.getArguments().getString("wineLibrary") == "true")
        val inst = InstrumentationRegistry.getInstrumentation()
        val context = inst.targetContext
        val activity = inst.startActivitySync(Intent(context, WineTestActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        val base = Files.createTempDirectory(context.filesDir.toPath(), "test-library-").toFile()
        val prefs = context.getSharedPreferences(base.name, 0)
        val wine = WineRuntime(context, base)
        try {
            wine.installArchive({ File(context.filesDir, "wine-test.zip").inputStream() }) { _, _ -> }
            val other = wine.container(1)
            val target = wine.container(2)
            val exe = File(target, "home/.wine/drive_c/程序 Files/记事本.EXE")
            exe.parentFile!!.mkdirs()
            File(target, "home/.wine/drive_c/windows/system32/notepad.exe").copyTo(exe)
            val shared = File(wine.home, "Downloads/记事本.exe")
            shared.parentFile!!.mkdirs()
            exe.copyTo(shared)
            prefs.edit().putInt("count", 3).putInt("selected", 2).putString("profile-2", "saved")
                .putStringSet("programs-2", setOf("记事本.exe")).putStringSet("programs-1", setOf("other.msi")).commit()
            val library = WineLibrary(prefs)
            val local = wine.files(2).executable("C:/程序 Files/记事本.exe")
            assertEquals(exe, local.file)
            assertEquals(shared, wine.files(1).executable("D:/Downloads/记事本.EXE").file)
            assertFalse(library.add(2, "D:\\Downloads\\记事本.exe"))
            assertTrue(library.add(2, local.path))
            assertEquals(2, library.programs(2).size)
            library.remove(2, local.path)
            assertTrue(exe.isFile)
            assertTrue(library.add(2, local.path))
            library.setHidden(2, setOf("7-Zip"))
            assertEquals(setOf("7-Zip"), WineLibrary(prefs).hidden(2))
            val dock = LaunchPreferences(context, base.name)
            dock.setHiddenApps(true, setOf("builtin:Mousepad"))
            assertTrue(dock.hiddenApps(false).isEmpty())
            assertEquals(setOf("builtin:Mousepad"), LaunchPreferences(context, base.name).hiddenApps(true))
            dock.setHiddenApps(true, emptySet())
            assertTrue(LaunchPreferences(context, base.name).hiddenApps(true).isEmpty())

            val state = WineState(WineProfile(), library.programs(2))
            wine.snapshots.create(2, "test", state)
            val roster = WineContainers.load(prefs)
            assertEquals(listOf(1, 2, 3), roster.ids)
            // Simulate a stop immediately after the preferences transaction.
            library.retire(2, roster.remove(2))
            val restart = WineLibrary(prefs)
            assertEquals(listOf(2), restart.pending())
            assertEquals(WineContainers(3, listOf(1, 3), 3), WineContainers.load(prefs))
            assertFalse(prefs.contains("profile-2"))
            assertTrue(restart.programs(2).isEmpty() && restart.hidden(2).isEmpty())
            assertEquals(listOf("other.msi"), restart.programs(1))
            for (suffix in listOf(".new", ".restoring", ".previous")) File(base, "containers/2$suffix").mkdir()
            for (id in restart.pending()) {
                wine.deleteContainer(id) {}
                restart.cleaned(id)
            }
            assertTrue(restart.pending().isEmpty())
            assertFalse(File(base, "snapshots/2").exists())
            assertEquals(listOf("1"), File(base, "containers").list()!!.toList())
            assertTrue(File(other, "home/.wine/user.reg").isFile)
            assertTrue(shared.isFile)
            assertTrue(wine.installed())
        } finally {
            inst.runOnMainSync { activity.finish() }
            context.deleteSharedPreferences(base.name)
            cleanWineTree(base)
        }
    }
}
