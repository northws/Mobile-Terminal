package dev.warpterminal.mobile

import android.os.Bundle
import android.system.Os
import android.system.OsConstants
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.nio.file.Files
import java.util.concurrent.TimeUnit
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class UmlRamTest {
    @Test fun reclaimInAppSandbox() {
        val expected = InstrumentationRegistry.getArguments().getString("umlRam")
        assumeTrue(expected != null)
        require(expected == "file" || expected == "memfd")
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val native = context.applicationInfo.nativeLibraryDir
        val suffix = if (Os.sysconf(OsConstants._SC_PAGESIZE) == 16384L) "16k" else ""
        val directory = Files.createTempDirectory(context.cacheDir.toPath(), "ram").toFile()
        try {
            val initrd = File(directory, "initrd")
            instrumentation.context.assets.open("parallel-initrd.bin").use { input ->
                initrd.outputStream().use { output -> input.copyTo(output) }
            }
            val resources = UmlResources(4, 512, parallelStub = true, preferSharedRam = expected == "memfd")
            val log = File(directory, "boot.log")
            val command = listOf("$native/libumlconsole.so", "$native/libuml$suffix.so") +
                resources.kernelArgs + listOf("umid=ram", "seccomp=auto", "stub_exe=$native/libstub$suffix.so",
                    "initrd=$initrd", "rdinit=/init", "workers=4", "free_pages=1", "panic=-1",
                    "con=null", "con0=fd:0,fd:1")
            val process = ProcessBuilder(command).directory(directory).redirectErrorStream(true).redirectOutput(log)
                .apply {
                    environment().clear()
                    environment()["TMPDIR"] = directory.path
                    environment()["HOME"] = directory.path
                }.start()
            try {
                assertTrue("UML timed out", process.waitFor(120, TimeUnit.SECONDS))
                assertEquals(0, process.exitValue())
            } finally {
                process.outputStream.close()
                if (process.isAlive) process.destroyForcibly().waitFor()
            }
            val text = log.readText()
            val status = UmlBootStatus.parse(text)
            val result = text.lineSequence().filter {
                it.startsWith("UML memfd") || it.startsWith("UML RAM backing:") ||
                    it.startsWith("reclaim_sample ") || it.startsWith("test status=") || it.startsWith("reclaim PASS")
            }.joinToString("\n")
            instrumentation.sendStatus(2, Bundle().apply { putString("ram", result) })
            assertEquals(result, expected, status?.ram)
            assertEquals(UmlCpuStatus(4, "SECCOMP", true, false), status?.cpu)
            assertTrue(result, text.contains("reclaim PASS") && text.contains("test status=0") &&
                text.contains("reboot: Power down"))
        } finally {
            directory.deleteRecursively()
        }
    }
}
