package dev.warpterminal.mobile

import android.content.ContextWrapper
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.DataOutputStream
import java.io.File
import java.nio.file.Files
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class UmlSessionTest {
    // Opt in to downloading APT indexes and hello-world. Never use an installed user's disk.
    @Test fun offlineInstallBootNetworkDockerAndPoweroff() = runBlocking {
        assumeTrue(InstrumentationRegistry.getArguments().getString("uml") == "true" && umlSupported())
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val temp = Files.createTempDirectory(context.filesDir.toPath(), "vm").toFile()
        val isolated = object : ContextWrapper(context) {
            override fun getFilesDir(): File = temp
            override fun getCacheDir(): File = temp
        }
        val runtime = UmlEnvironment(isolated)
        val reader = Executors.newSingleThreadExecutor()
        try {
            runtime.install { _, _ -> }
            assertTrue(runtime.installed())
            val downloads = File(runtime.home, "Downloads").apply { mkdirs() }
            File(downloads, "host").writeText("exchange")
            runtime.beginSession()
            val process = runtime.spawn()
            try {
                val verified = reader.submit<Boolean> {
                    val sink = DataOutputStream(process.outputStream)
                    var sent = false
                    var docker = false
                    var passed = false
                    process.inputStream.bufferedReader().useLines { lines ->
                        for (line in lines) {
                            if (!sent && line.contains("Mobile Terminal UML Debian.")) {
                                sent = true
                                val command = ("cp /host/Downloads/host /host/guest && mobile-terminal-verify " +
                                    "&& echo UML-TEST-OK || echo UML-TEST-FAIL\r").toByteArray()
                                sink.writeInt(command.size)
                                sink.write(command)
                                sink.flush()
                            }
                            if (line.contains("Hello from Docker!")) docker = true
                            if (line == "UML-TEST-OK" || line == "UML-TEST-FAIL") {
                                passed = line == "UML-TEST-OK" && docker
                                runtime.request(UmlAction.SHUTDOWN)
                            }
                        }
                    }
                    passed
                }
                assertTrue(verified.get(20, TimeUnit.MINUTES))
                assertTrue(process.waitFor(30, TimeUnit.SECONDS))
                assertEquals(0, process.exitValue())
                assertEquals("exchange", File(runtime.home, "guest").readText())
            } finally {
                if (process.isAlive) {
                    runtime.request(UmlAction.SHUTDOWN)
                    if (!process.waitFor(90, TimeUnit.SECONDS)) process.destroy()
                }
                runtime.guestExited(process)
            }
        } finally {
            reader.shutdownNow()
            temp.deleteRecursively()
        }
    }
}
