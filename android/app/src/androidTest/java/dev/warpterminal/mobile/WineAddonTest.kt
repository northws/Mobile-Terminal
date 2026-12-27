package dev.warpterminal.mobile

import android.content.Intent
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.nio.file.Files
import java.util.concurrent.TimeUnit
import java.util.zip.ZipFile
import kotlinx.coroutines.*
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class WineAddonTest {
    @Test fun extensions() = runBlocking {
        assumeTrue(InstrumentationRegistry.getArguments().getString("wineAddons") == "true")
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val activity = instrumentation.startActivitySync(Intent(context, WineTestActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        val base = Files.createTempDirectory(context.filesDir.toPath(), "test-addons-").toFile()
        val wine = WineRuntime(context, base)
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
        var next = 0
        val sessions = GraphicsSessions(context, LinuxEnvironment(context), scope, { ++next }, {}, {})
        try {
            wine.installArchive({ File(context.filesDir, "wine-test.zip").inputStream() }) { _, _ -> }
            val first = wine.container(1)
            val drive = File(first, "home/.wine/drive_c")
            val userFile = File(drive, "preserve.txt").apply { writeText("keep") }
            // Simulate an existing prefix and an incomplete default package after an update.
            val defaults = File(base, "${BuildConfig.WINLATOR_REV}/usr/share/wine")
            val missing = File(defaults, "gecko/wine-gecko-2.47.4-x86/VERSION")
            assertTrue(missing.delete())
            val interrupted = runCatching { wine.prepareDefaults { throw CancellationException("test") } }
            assertTrue(interrupted.exceptionOrNull() is CancellationException)
            assertEquals("keep", userFile.readText())
            wine.installArchive({ error("unexpected base download") }) { _, _ -> }
            assertTrue(missing.isFile)
            assertEquals(first, wine.container(1))
            val addon = WineAddon.VCRUN2010
            val dll = File(drive, "windows/system32/msvcr100.dll")
            val original = dll.readBytes()
            val bad = runCatching { wine.changeAddon(1, addon, false, { byteArrayOf(1, 2).inputStream() }) {} }
            assertTrue(bad.exceptionOrNull() is IllegalArgumentException)
            assertArrayEquals(original, dll.readBytes())
            assertTrue(wine.installedAddons(1).isEmpty())
            val archive = File(context.filesDir, "wine-addons.zip")
            val cancelled = runCatching {
                wine.changeAddon(1, addon, false, { archive.inputStream() }) { throw CancellationException("test") }
            }
            assertTrue(cancelled.exceptionOrNull() is CancellationException)
            assertArrayEquals(original, dll.readBytes())
            ZipFile(archive).use { zip ->
                for (entry in WineAddon.entries) {
                    val open = entry.asset?.let { asset ->
                        { if (entry == addon) archive.inputStream() else zip.getInputStream(zip.getEntry(asset.name)) }
                    }
                    wine.changeAddon(1, entry, false, open) {}
                }
            }
            assertEquals(WineAddon.entries.toSet(), wine.installedAddons(1))
            assertTrue(wine.installedAddons(2).isEmpty())
            assertFalse(original.contentEquals(dll.readBytes()))
            withContext(Dispatchers.Main) { sessions.prepare(); sessions.activate() }
            wine.configure(first, WineProfile(sound = false))
            val failures = mutableListOf<String>()
            try {
                val desktop = wine.launch(first, emptyList())
                delay(2600)
                check(desktop.isAlive)
                fun probe(label: String, vararg args: String) {
                    val p = wine.run(first, args.toList())
                    val code = if (p.waitFor(65, TimeUnit.SECONDS)) p.exitValue() else { p.destroyForcibly(); -1 }
                    android.util.Log.i("WineTest", "$label code=$code")
                    if (code != 0) failures.add("$label code=$code")
                }
                for (arch in listOf("x86_64", "i686")) {
                    val exe = "mt-$arch.exe"
                    File(context.filesDir, exe).copyTo(File(drive, exe))
                    for (mode in listOf("fonts", "vcrun2010", "gecko")) probe("$arch-$mode", "C:\\$exe", mode)
                }
                File(drive, "test.cs").writeText("class Test { static int Main() { return System.Type.GetType(\"Mono.Runtime\") == null ? 1 : 0; } }")
                probe("mcs", "Z:\\usr\\share\\wine\\mono\\wine-mono-10.1.0\\lib\\mono\\4.5\\mcs.exe", "/out:C:\\test.exe", "C:\\test.cs")
                probe("mono", "C:\\test.exe")
            } finally { wine.run(first, listOf("-k"), true).waitFor(10, TimeUnit.SECONDS) }
            File(first, "addons/vcrun2010/installed").delete()
            wine.configure(first, WineProfile())
            assertArrayEquals(original, dll.readBytes())
            val custom = File(drive, "windows/system32/dsound.dll").apply { writeText("custom") }
            for (entry in WineAddon.entries) wine.changeAddon(1, entry, true, null) {}
            assertTrue(wine.installedAddons(1).isEmpty())
            assertEquals("custom", custom.readText())
            assertEquals("keep", userFile.readText())
            assertTrue(failures.toString(), failures.isEmpty())
        } finally {
            withContext(Dispatchers.Main) { sessions.dispose(); scope.cancel(); activity.finish() }
            cleanWineTree(base)
        }
    }
}
