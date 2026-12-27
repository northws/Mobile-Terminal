package dev.warpterminal.mobile

import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class WinePreviewGpuTest {
    // Explicit opt-in for the isolated preview package. Never open a user's prefix.
    @Test fun installComponents() = runBlocking {
        assumeTrue(InstrumentationRegistry.getArguments().getString("winePreviewGpu") == "true")
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        require(context.packageName.endsWith(".beta.preview"))
        val wine = WineRuntime(context)
        check(wine.installed())
        val zip = File(context.filesDir, "wine-gpu-test.zip")
        wine.installGpuArchive({ zip.inputStream() }) {}
        assertTrue(wine.gpuInstalled())
    }
}
