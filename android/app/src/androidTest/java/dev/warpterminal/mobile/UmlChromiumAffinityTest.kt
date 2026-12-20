package dev.warpterminal.mobile

import android.content.ComponentName
import android.content.Context
import android.content.ContextWrapper
import android.content.Intent
import android.content.ServiceConnection
import android.os.Bundle
import android.os.IBinder
import android.os.SystemClock
import android.view.WindowManager
import android.widget.FrameLayout
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.DataOutputStream
import java.io.File
import java.io.RandomAccessFile
import java.nio.file.Files
import java.util.concurrent.Executors
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.withTimeoutOrNull
import me.phie.tawc.compositor.NativeBridge
import org.json.JSONObject
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class UmlChromiumAffinityTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val options = InstrumentationRegistry.getArguments()

    private fun progress(stage: String, data: Pair<String, String>? = null) {
        instrumentation.sendStatus(2, Bundle().apply {
            putString("waylandStage", stage)
            data?.let { putString(it.first, it.second) }
        })
    }

    private fun option(name: String, fallback: Int, allowed: IntRange): Int {
        val value = options.getString(name) ?: return fallback
        return requireNotNull(value.toIntOrNull()?.takeIf { it in allowed }) { "$name must be in $allowed" }
    }

    @Test fun chromiumAffinityInForegroundWayland() = runBlocking {
        assumeTrue(options.getString("umlChromiumAffinity") == "true")
        val context = instrumentation.targetContext
        check(context.packageName in setOf("dev.warpterminal.mobile.beta.preview", "dev.warpterminal.mobile.beta.perfqa")) {
            "Install an isolated test APK"
        }
        check(umlSupported()) { "UML is unavailable on this device" }
        val mode = options.getString("waylandBenchmarkMode") ?: "affinity"
        val cores = option("umlCpus", 6, if (mode == "uml-default-video") 2..8 else 5..8)
        val pairs = option("waylandPairs", 3, 1..8)
        val background = option("waylandBackgroundWorkers", 4, 1..8)
        val memory = option("umlMemoryMiB", 3072, 2048..8192)
        val minHeight = option("waylandMinHeight", 240, 150..2048)
        check(mode in setOf("affinity", "uml-affinity", "uml-default-video")) { "Unknown benchmark mode" }
        val first = options.getString("waylandFirstPolicy") ?: "auto"
        check(first in setOf("auto", "off")) { "Select auto or off" }
        val uploaded = options.getString("waylandScript") ?: "uml-wayland-bench.cjs"
        check(uploaded.matches(Regex("""uml-wayland-bench(?:-[a-zA-Z0-9-]{1,48})?[.]cjs"""))) { "Invalid script name" }
        val script = File(context.cacheDir, uploaded)
        check(script.isFile && script.length() in 1L..1_048_576L) { "Upload the benchmark to the preview app cache first" }
        val video = options.getString("waylandVideo") == "true"
        require(mode != "uml-default-video" || video)
        val clip = File(context.cacheDir, "$uploaded.mp4")
        if (video) check(clip.isFile && clip.length() in 1L..33_554_432L) { "Upload the MP4 fixture first" }

        val connected = CompletableDeferred<TerminalService>()
        val serviceIntent = Intent(context, TerminalService::class.java)
        val connection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName, binder: IBinder) {
                connected.complete((binder as TerminalService.LocalBinder).service)
            }
            override fun onServiceDisconnected(name: ComponentName) = Unit
        }
        check(context.bindService(serviceIntent, connection, Context.BIND_AUTO_CREATE)) { "Could not bind terminal service" }
        val temp = Files.createTempDirectory(context.filesDir.toPath(), "wayland-").toFile()
        val isolated = object : ContextWrapper(context) {
            override fun getSharedPreferences(name: String, mode: Int) = context.getSharedPreferences(temp.name, mode)
            override fun getFilesDir(): File = temp
            override fun getCacheDir(): File = temp
        }
        val runtime = UmlEnvironment(isolated)
        try {
            val service = withTimeout(10_000) { connected.await() }
            service.awaitInitialCheck()
            withContext(Dispatchers.Main) {
                check(service.tabs.isEmpty() && !service.uml.running() && service.graphics.activeCount == 0 &&
                      !NativeBridge.nativeIsCompositorRunning()) { "Close preview sessions before starting this test" }
            }
            val resources = UmlResources(cores, memory, 16, options.getString("umlParallel") != "false")
            check(runtime.limits.accepts(resources)) { "Requested CPU or memory exceeds device limits" }
            runtime.setResourcesWhileStopped(resources)
            runtime.setWaylandWhileStopped(true)

            ActivityScenario.launch(MainActivity::class.java).use { scenario ->
                lateinit var host: FrameLayout
                scenario.onActivity { activity ->
                    activity.window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                    host = FrameLayout(activity)
                    activity.setContentView(host)
                    context.startForegroundService(serviceIntent.setAction(TerminalService.KEEP_ALIVE))
                }
                progress("prepare", "configuration" to "cpus=$cores pairs=$pairs workers=$background mode=$mode parallel=${resources.parallelStub}")
                withContext(Dispatchers.Main) {
                    service.graphics.prepare(enableX11 = false)
                    service.graphics.activate()
                }
                progress("install")
                runtime.install { _, _ -> }
                val downloads = File(runtime.home, "Downloads").apply { mkdirs() }
                script.copyTo(File(downloads, "wayland-bench.cjs"))
                if (video) clip.copyTo(File(downloads, "wayland-bench.mp4"))
                val videoArg = if (video) " /host/Downloads/wayland-bench.mp4" else ""
                val gate = File(downloads, "wayland-surface-ready")
                progress("boot")
                runtime.beginSession()
                val guest = withContext(Dispatchers.IO) { runtime.spawn() }
                Console(guest).use { console ->
                    try {
                        console.await(120, "Debian boot") { "Mobile Terminal UML Debian." in it }
                        progress("virgl")
                        runtime.startVirgl(enableIcd = false)
                        progress("wayland")
                        runtime.startWayland()
                        repeat(pairs) { pair ->
                            val other = if (first == "auto") "off" else "auto"
                            val order = if (pair % 2 == 0) listOf(first, other) else listOf(other, first)
                            for (policy in order) {
                                val label = "${pair + 1}-$policy"
                                val stateBefore = compositorState()
                                check(!gate.exists() || gate.delete()) { "Could not reset test surface acknowledgement" }
                                progress("browser-launch", "trial" to label)
                                console.send("timeout -k 5 125 uml-wayland env UML_CHROMIUM_AFFINITY=$policy " +
                                    "UML_BENCH_BACKGROUND_WORKERS=$background UML_BENCH_MIN_VIEWPORT_HEIGHT=$minHeight " +
                                    "UML_BENCH_WAYLAND_READY=/host/Downloads/wayland-surface-ready " +
                                    "/usr/local/lib/uml-webgpu/node /host/Downloads/wayland-bench.cjs $mode$videoArg; " +
                                    "printf '\\nUML-WAYQA-EXIT-%s\\n' \"\$?\"\n")
                                val ready = console.await(70, "browser launch $label") {
                                    it == "affinity-waiting-surface" || it.startsWith("UML-WAYQA-EXIT-")
                                }
                                check(ready == "affinity-waiting-surface") { "Browser failed before its surface was ready: $ready. ${console.recent()}" }
                                val view = awaitSurface(scenario, host, service, minHeight, stateBefore,
                                    if (mode == "uml-default-video") "UML video test" else "Chromium input timing")
                                progress("surface", "trial" to label)
                                check(gate.createNewFile()) { "Could not acknowledge the test surface" }
                                val (line, frames) = awaitReport(scenario, view, console, label)
                                val report = JSONObject(line.removePrefix("affinity "))
                                validate(report, mode, policy, cores, background)
                                check(report.has("video") == video) { "Video fixture mismatch" }
                                progress("trial-verified", "affinity" to report.put("pair", pair + 1)
                                    .put("hostFrameDelta", frames).toString())
                                check(console.await(25, "browser exit $label") { it.startsWith("UML-WAYQA-EXIT-") } == "UML-WAYQA-EXIT-0") {
                                    "Browser or Waypipe exited with an error: ${console.recent()}"
                                }
                                scenario.onActivity { host.removeAllViews() }
                                withTimeout(12_000) {
                                    while (withContext(Dispatchers.Main) { service.graphics.activeCount } != 0) delay(100)
                                }
                            }
                        }
                        val status = runtime.cpuStatus()
                        check(status == UmlCpuStatus(cores, "SECCOMP", resources.parallelStub, false)) {
                            "Guest CPU status mismatch: $status"
                        }
                        progress("shutdown")
                        console.send("exit\n")
                        val exited = withContext(Dispatchers.IO) { guest.waitFor(125, TimeUnit.SECONDS) }
                        check(exited && guest.exitValue() == 0) {
                            val outcome = if (exited) "exit code ${guest.exitValue()}" else "still running after 125 s"
                            "Test guest did not shut down normally ($outcome, last CPU status=$status). ${console.recent()}"
                        }
                        checkCleanDisk(File(temp, "uml/debian.ext4"))
                        progress("verified")
                    } finally {
                        scenario.onActivity { host.removeAllViews() }
                        if (guest.isAlive) {
                            runtime.request(UmlAction.SHUTDOWN)
                            withContext(Dispatchers.IO) {
                                if (!guest.waitFor(45, TimeUnit.SECONDS)) {
                                    guest.destroy()
                                    guest.waitFor(20, TimeUnit.SECONDS)
                                }
                            }
                        }
                        runtime.guestExited(guest)
                    }
                }
            }
        } finally {
            context.unbindService(connection)
            context.deleteSharedPreferences(temp.name)
            temp.deleteRecursively()
        }
    }

    private fun checkCleanDisk(file: File) {
        RandomAccessFile(file, "r").use { disk ->
            disk.seek(1024L + 56)
            check(disk.readUnsignedByte() == 0x53 && disk.readUnsignedByte() == 0xef &&
                  disk.readUnsignedByte() and 3 == 1) { "Test disk state is not clean" }
            disk.seek(1024L + 96)
            check(disk.readUnsignedByte() and 4 == 0) { "Test disk needs journal replay" }
        }
    }

    private data class CompositorState(val frames: Long, val toplevels: Int)

    private fun compositorState(): CompositorState {
        val fields = NativeBridge.nativeQueryState().orEmpty().split(' ').mapNotNull { field ->
            val parts = field.split('=', limit = 2)
            if (parts.size == 2) parts[0] to parts[1] else null
        }.toMap()
        check(fields["xwayland_running"] == "false" && fields["x11_surfaces"] == "0") { "Test compositor did not stay on native Wayland" }
        return CompositorState(requireNotNull(fields["frames"]?.toLongOrNull()), requireNotNull(fields["toplevels"]?.toIntOrNull()))
    }

    private suspend fun awaitSurface(scenario: ActivityScenario<MainActivity>, host: FrameLayout,
        service: TerminalService, minHeight: Int, baseline: CompositorState, title: String): GraphicsView {
        var view: GraphicsView? = null
        var active = false
        val ready = withTimeoutOrNull(25_000) {
            while (!active) {
                scenario.onActivity { activity ->
                    activity.window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                    if (view == null) {
                        val tab = service.graphics.tabs.singleOrNull { !it.pending && it.error == null && title in it.title }
                        if (tab != null) {
                            val surface = GraphicsView(activity, tab.windowId, detached = false)
                            host.addView(surface, FrameLayout.LayoutParams(-1, -1))
                            view = surface
                        }
                    }
                    active = view?.let { isForeground(it, minHeight) } == true
                }
                val state = compositorState()
                active = active && state.toplevels == 1 && state.frames > baseline.frames
                if (!active) delay(100)
            }
            view
        }
        return checkNotNull(ready) { "Chromium never presented a focused Wayland surface" }
    }

    private fun isForeground(view: GraphicsView, minHeight: Int = 1): Boolean =
        view.hasWindowFocus() && view.isShown && view.holder.surface.isValid && NativeBridge.isAttached(view) &&
            view.width > 0 && view.height >= minHeight

    private suspend fun awaitReport(scenario: ActivityScenario<MainActivity>, view: GraphicsView, console: Console,
        label: String): Pair<String, Long> {
        val present = compositorState().frames
        var dimensions = 0 to 0
        scenario.onActivity { dimensions = view.width to view.height }
        var high = present
        var lostFrames = 0
        return withTimeout(95_000) {
            var report: String? = null
            while (report == null) {
                val line = console.poll()
                if (line?.startsWith("affinity {") == true) {
                    report = line
                    continue
                }
                check(line == null || !line.startsWith("UML-WAYQA-EXIT-")) { "Browser failed during trial $label. ${console.recent()}" }
                val state = compositorState()
                high = maxOf(high, state.frames)
                var focused = false
                scenario.onActivity {
                    focused = isForeground(view) && dimensions == (view.width to view.height)
                }
                if (!focused) lostFrames++ else lostFrames = 0
                check(lostFrames < 3) { "The Android Wayland view lost focus, size or surface during trial $label" }
            }
            high = maxOf(high, compositorState().frames)
            check(high > present) { "The Android compositor did not publish new frames during trial $label" }
            report to (high - present)
        }
    }

    private fun validate(report: JSONObject, mode: String, policy: String, cores: Int, background: Int) {
        check(report.getString("mode") == mode && report.getString("policy") == policy)
        val full = "0-${cores - 1}"
        check(report.getString("runnerCpus") == full)
        check(report.getString("browserCpus") == if (policy == "auto" && cores > 4) "1-3" else full)
        if (mode == "uml-default-video") {
            val video = report.getJSONObject("video")
            check(report.getInt("inputs") == 0 && report.getJSONObject("background").getInt("workers") == 0)
            check(video.getInt("sharedImages") >= video.getInt("playbackFrames") && video.getInt("coloredPixels") > 0)
            return
        }
        check(report.getInt("inputs") == 120 && report.getInt("frameIntervals") > 0)
        for (name in listOf("handlerMs", "secondRafMs", "frameIntervalMs")) {
            val metric = report.getJSONObject(name)
            val quantiles = listOf("p50", "p95", "p99", "max").map(metric::getDouble)
            check(quantiles.all { it.isFinite() && it >= 0 } && quantiles.zipWithNext().all { it.first <= it.second })
        }
        val workerStats = report.getJSONObject("background")
        val blocks = workerStats.getJSONArray("blocks")
        check(workerStats.getInt("workers") == background && blocks.length() == background &&
              (0 until blocks.length()).all { blocks.getInt(it) > 0 } &&
              workerStats.getLong("iterationsPerSecond") > 0 && workerStats.getLong("elapsedMs") > 0)
    }

    private class Console(process: Process) : AutoCloseable {
        private val executor = Executors.newSingleThreadExecutor()
        private val lines = LinkedBlockingQueue<String>()
        private val writer = DataOutputStream(process.outputStream)
        private val diagnostics = ArrayDeque<String>()

        fun recent(): String = synchronized(diagnostics) { diagnostics.joinToString(" | ") }

        init {
            executor.submit {
                try {
                    process.inputStream.bufferedReader().forEachLine { raw ->
                        val line = raw.trim()
                        if (line.startsWith("affinity") || line.startsWith("UML-WAYQA-EXIT-") ||
                            "Mobile Terminal UML Debian." in line) lines.offer(line)
                        if (line.isNotBlank() && !line.startsWith("timeout -k") && !line.startsWith("UML-WAYQA-EXIT-")) {
                            synchronized(diagnostics) {
                                if (diagnostics.size == 8) diagnostics.removeFirst()
                                diagnostics.addLast(line.take(220))
                            }
                        }
                    }
                } finally {
                    lines.offer("UML-WAYQA-EXIT-console-closed")
                }
            }
        }

        fun send(command: String) {
            val bytes = command.toByteArray()
            writer.writeInt(bytes.size)
            writer.write(bytes)
            writer.flush()
        }

        suspend fun poll(): String? = withContext(Dispatchers.IO) { lines.poll(100, TimeUnit.MILLISECONDS) }

        suspend fun await(seconds: Long, stage: String, matches: (String) -> Boolean): String {
            val deadline = SystemClock.elapsedRealtime() + seconds * 1000
            while (SystemClock.elapsedRealtime() < deadline) {
                val line = poll() ?: continue
                if (matches(line)) return line
                check(line != "UML-WAYQA-EXIT-console-closed") { "Guest console closed during $stage" }
            }
            error("Timed out during $stage. ${recent()}")
        }

        override fun close() {
            writer.close()
            executor.shutdownNow()
        }
    }
}
