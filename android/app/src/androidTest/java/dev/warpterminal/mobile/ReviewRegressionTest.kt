package dev.warpterminal.mobile

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.graphics.Color
import android.graphics.PixelFormat
import android.media.Image
import android.media.ImageReader
import android.net.LocalSocket
import android.net.LocalSocketAddress
import android.net.Uri
import android.os.Debug
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.Looper
import android.view.FrameMetrics
import android.view.Window
import androidx.compose.ui.node.RootForTest
import androidx.compose.ui.semantics.SemanticsNode
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextMeasurer
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.font.createFontFamilyResolver
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.Constraints
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.sp
import androidx.core.view.descendants
import androidx.test.core.app.ActivityScenario
import androidx.test.platform.app.InstrumentationRegistry
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.File
import java.util.UUID
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test

class ReviewRegressionTest {
    private val context = InstrumentationRegistry.getInstrumentation().targetContext

    // Only the isolated APK may switch backends or create a temporary shortcut.
    private fun isolatedTest(test: suspend (TerminalService) -> Unit) = runBlocking {
        assumeTrue(context.packageName.endsWith(".beta.preview"))
        val connected = CompletableDeferred<TerminalService>()
        val connection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName, binder: IBinder) {
                connected.complete((binder as TerminalService.LocalBinder).service)
            }
            override fun onServiceDisconnected(name: ComponentName) = Unit
        }
        check(context.bindService(Intent(context, TerminalService::class.java), connection, Context.BIND_AUTO_CREATE))
        try {
            val service = withTimeout(5000) { connected.await() }
            service.awaitInitialCheck()
            val original = checkNotNull(service.backendChoice)
            check(service.tabs.isEmpty() && !service.uml.running())
            try { test(service) } finally {
                withContext(Dispatchers.Main) {
                    service.tabs.toList().forEach(service::closeTab)
                    withTimeout(10000) {
                        while (service.backendChoice != original) {
                            service.switchBackend(original)
                            delay(100)
                        }
                    }
                }
            }
        } finally { context.unbindService(connection) }
    }

    @Test fun videoIgnoresOtherWindowAndStaleSurface() = runBlocking {
        withContext(Dispatchers.Main) {
            val player = UmlVideoPlayer()
            val a = Any()
            val b = Any()
            player.foreground(a)
            player.foreground(b)
            var stops = 0
            val video = UmlVideo(1f) { stops++ }
            player.begin(video)
            val first = android.view.SurfaceView(context)
            val second = android.view.SurfaceView(context)
            val stale = video.callback(first)
            val active = video.callback(second)
            active.surfaceChanged(second.holder, 1, 1920, 1080)
            stale.surfaceChanged(first.holder, 1, 0, 0)
            stale.surfaceDestroyed(first.holder)
            player.destroy(a)
            assertEquals(1920 to 1080, video.bounds)
            assertEquals(0, stops)
            active.surfaceDestroyed(second.holder)
            player.destroy(b)
            assertEquals(1, stops)
        }
    }

    @Test fun busyVideoDoesNotConsumeVaOrBlockReset() = isolatedTest { service ->
        assumeTrue(android.os.Build.VERSION.SDK_INT >= 33)
        val path = File(context.cacheDir, "handoff-${UUID.randomUUID().toString().take(8)}.sock")
        fun checkBusy(mode: Int) {
            LocalSocket().use { peer ->
                peer.connect(LocalSocketAddress(path.path, LocalSocketAddress.Namespace.FILESYSTEM))
                peer.soTimeout = 2000
                val writer = DataOutputStream(peer.outputStream.buffered())
                for (word in intArrayOf(0x554d5631, mode, 320, 240, 30, 800000)) writer.writeInt(word)
                writer.flush()
                assertEquals(-1, DataInputStream(peer.inputStream).readInt())
            }
        }
        try {
            UmlMediaBridge(path, service.uml.videoPlayer).use {
                videoStream(path, 4) {
                    videoStream(path, 7) {
                        checkBusy(4)
                        checkBusy(6)
                        checkBusy(7)
                    }
                }
                // A reset is peer EOF with no EOS notification.
                videoStream(path, 6) { }
                videoStream(path, 4) { }
            }
        } finally { path.delete() }
    }

    // Exercise both standalone display paths with a fresh, local AVC stream.
    // No network, guest disk writes or user media are involved.
    @Test fun standaloneVideoSurvivesClosingMain() = isolatedTest { service ->
        assumeTrue(android.os.Build.VERSION.SDK_INT >= 33)
        val key = UUID.randomUUID().toString()
        val path = File(context.cacheDir, "video-${key.take(8)}.sock")
        val request = Intent(WindowLinks.REOPEN, Uri.parse("mobile-terminal://tab/$key"), context,
            TabWindowActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or
                Intent.FLAG_ACTIVITY_NEW_DOCUMENT or Intent.FLAG_ACTIVITY_LAUNCH_ADJACENT)
        try {
            withContext(Dispatchers.Main) {
                service.switchBackend(LinuxBackendChoice.TAWCROOT)
                check(service.installation == Installation.Ready)
                WindowLinks(context).save(key, TabLaunch.Shell(DEBIAN_HOME))
            }
            UmlMediaBridge(path, service.uml.videoPlayer).use {
                val pictures = mutableListOf<ByteArray>()
                val i420 = ByteArray(320 * 240 * 3 / 2) { 127 }
                videoStream(path, 1) { transfer ->
                    repeat(30) { i ->
                        i420.fill((32 + i * 5).toByte(), 0, 320 * 240)
                        pictures.addAll(transfer(i420))
                    }
                    pictures.addAll(transfer(byteArrayOf()))
                }
                // AVC encoders may emit codec configuration separately.
                if (pictures.size == 31) {
                    val config = pictures.removeAt(0)
                    pictures[0] = config + pictures[0]
                }
                assertEquals(30, pictures.size)
                for (mode in listOf(3, 5)) {
                    ActivityScenario.launch(MainActivity::class.java).use { main ->
                        ActivityScenario.launch<TabWindowActivity>(request).use { window ->
                            withContext(Dispatchers.Main) {
                                withTimeout(10000) { while (service.tabs.singleOrNull()?.ready != true) delay(50) }
                            }
                            var multiWindow = false
                            window.onActivity { multiWindow = it.isInMultiWindowMode }
                            videoStream(path, mode) { transfer ->
                                pictures.forEachIndexed { i, packet ->
                                    if (i == 15) main.close()
                                    assertTrue(transfer(packet).isEmpty())
                                }
                                val report = DataInputStream(transfer(byteArrayOf()).single().inputStream())
                                val submitted = report.readInt()
                                val displayed = report.readInt()
                                assertEquals(30, submitted)
                                assertTrue(displayed in 1..submitted)
                                InstrumentationRegistry.getInstrumentation().sendStatus(2, android.os.Bundle().apply {
                                    putString("standalone", "mode=$mode multiWindow=$multiWindow submitted=$submitted callbacks=$displayed")
                                })
                            }
                        }
                    }
                }
            }
        } finally {
            path.delete()
            context.getSharedPreferences("tab_shortcuts", Context.MODE_PRIVATE).edit().remove(key).commit()
        }
    }

    private fun videoStream(path: File, mode: Int, body: ((ByteArray) -> List<ByteArray>) -> Unit) {
        LocalSocket().use { socket ->
            socket.connect(LocalSocketAddress(path.path, LocalSocketAddress.Namespace.FILESYSTEM))
            socket.soTimeout = 10000
            val writer = DataOutputStream(socket.outputStream.buffered())
            val reader = DataInputStream(socket.inputStream.buffered())
            for (word in intArrayOf(0x554d5631, mode, 320, 240, 30, 800000)) writer.writeInt(word)
            writer.flush()
            val length = reader.readInt()
            check(length in 1..256)
            reader.readFully(ByteArray(length))
            body { packet ->
                writer.writeInt(packet.size)
                writer.write(packet)
                writer.flush()
                buildList {
                    while (true) {
                        val size = reader.readInt()
                        if (size == 0) break
                        check(size in 1..1048576)
                        add(ByteArray(size).also { reader.readFully(it) })
                    }
                }
            }
        }
    }

    @Test fun commandBlockSnapshotCost() {
        // This records the three local stages without turning the instrumentation
        // test into a long-running whole-window benchmark.
        val measure = TextMeasurer(createFontFamilyResolver(context), Density(context), LayoutDirection.Ltr, 0)
        val style = TextStyle(fontFamily = FontFamily.Monospace, fontSize = 14.sp)
        val constraints = Constraints(maxWidth = 1280)
        fun text(runs: List<Output>): AnnotatedString = buildAnnotatedString {
            for (run in runs) {
                if (!run.bold && run.foreground == null) append(run.text)
                else withStyle(SpanStyle(
                    color = run.foreground?.let { androidx.compose.ui.graphics.Color(it or 0xff000000.toInt()) }
                        ?: androidx.compose.ui.graphics.Color.Unspecified,
                    fontWeight = if (run.bold) FontWeight.Bold else null,
                )) { append(run.text) }
            }
        }
        val block = CommandBlock(1, "seq")
        val history = (1..3000).joinToString("") { "$it\n" }
        block.append(Output(history, null, false))
        val stable = block.sections().first()
        val samples = Array(6) { LongArray(20) }
        repeat(25) { i ->
            block.editLine("column", 0)
            block.editLine("clear_right", 0)
            block.append(Output("$i%", i % 2, true))
            val start = System.nanoTime()
            val runs = block.lines
            val a = System.nanoTime()
            val full = text(runs)
            val b = System.nanoTime()
            val old = measure.measure(full, style, constraints = constraints, skipCache = true)
            val c = System.nanoTime()
            val parts = block.sections()
            val d = System.nanoTime()
            val live = text(parts.last().runs)
            val e = System.nanoTime()
            val tail = measure.measure(live, style, constraints = constraints, skipCache = true)
            val f = System.nanoTime()
            assertSame(stable, parts.first())
            assertEquals("$history$i%", full.text)
            assertTrue(full.text.endsWith(live.text))
            assertTrue(tail.lineCount < old.lineCount)
            if (i >= 5) longArrayOf(a-start, b-a, c-b, d-c, e-d, f-e).forEachIndexed { j, value ->
                samples[j][i-5] = value
            }
        }
        val summary = samples.joinToString(" ") { it.sort(); "${it[9]}/${it[18]}/${it[19]}" }
        InstrumentationRegistry.getInstrumentation().sendStatus(2, android.os.Bundle().apply {
            putString("snapshot_ns", "full(runs,text,layout) live(runs,text,layout) $summary")
        })
    }

    private fun percentiles(values: List<Long>): String {
        val sorted = values.sorted()
        return listOf(50, 95, 99).joinToString("/") { sorted[(it * sorted.size - 1) / 100].toString() }
    }

    // Collect wall times and process counters without injecting keys or opening the IME.
    @Test fun terminalFramesAndReplyLatency() = isolatedTest { service ->
        assumeTrue(!context.getSharedPreferences("appearance", Context.MODE_PRIVATE).getBoolean("automaticIme", false))
        val instrument = InstrumentationRegistry.getInstrumentation()
        ActivityScenario.launch(MainActivity::class.java).use { main ->
            withContext(Dispatchers.Main) {
                service.switchBackend(LinuxBackendChoice.TAWCROOT)
                check(service.installation == Installation.Ready)
                fun terminal(): TerminalTab {
                    val id = checkNotNull(service.addTab())
                    return service.tabs.single { it.id == id }
                }
                val back = terminal()
                val front = terminal()
                withTimeout(15000) { while (!front.ready || !back.ready) delay(25) }
            }
            val window = CompletableDeferred<Window>()
            main.onActivity { window.complete(it.window) }
            val target = window.await()
            withContext(Dispatchers.Main) {
                val (back, front) = service.tabs.toList()
                fun counter(key: String) = Debug.getRuntimeStat("art.gc.$key")?.toLongOrNull()
                val colors = "for ((n=0;n<1800;n++)); do printf '\\033[3%dm%d\\033[0m\\n' \$((n%6+1)) \$n; done"
                for (mode in listOf("plain", "colors", "progress", "multi")) {
                    check(front.ready && back.ready && target.decorView.isShown)
                    val frames = mutableListOf<Long>()
                    val replies = mutableListOf<Long>()
                    var lost = 0
                    val listener = Window.OnFrameMetricsAvailableListener { _, frame, dropped ->
                        lost += dropped
                        frames.add(frame.getMetric(FrameMetrics.TOTAL_DURATION))
                    }
                    target.addOnFrameMetricsAvailableListener(listener, Handler(Looper.getMainLooper()))
                    try {
                        val begin = System.nanoTime()
                        val allocated = counter("bytes-allocated")
                        val blocked = counter("blocking-gc-time")
                        if (mode == "multi") {
                            back.draft = "for ((i=0;i<100;i++)); do seq 1 100; sleep .015; done"
                            back.submit()
                        }
                        val history = if (mode == "colors") colors else "seq 1 3000"
                        val prefix = if (mode == "progress") "\\r\\033[K" else "\\n"
                        front.draft = "$history; echo READY; for ((i=0;i<32;i++)); do read -rs r; printf '${prefix}reply=%s!' \"\$r\"; done; echo"
                        front.submit()
                        withTimeout(15000) {
                            while (!front.running || !front.blocks.last().lines.lastOrNull()?.text.orEmpty().contains("READY")) delay(10)
                            repeat(32) { i ->
                                delay(42)
                                front.replyDraft = i.toString()
                                val sent = System.nanoTime()
                                front.sendReply()
                                while (!front.blocks.last().lines.takeLast(2).joinToString("") { it.text }.contains("reply=$i!")) delay(1)
                                replies.add(System.nanoTime() - sent)
                            }
                            while (!front.ready || !back.ready) delay(20)
                        }
                        delay(100)
                        val duration = System.nanoTime() - begin
                        val rate = allocated?.let { (counter("bytes-allocated")!! - it) * 1_000_000_000L / duration }
                        val gc = blocked?.let { counter("blocking-gc-time")!! - it }
                        check(frames.isNotEmpty() && !front.blocks.last().truncated)
                        instrument.sendStatus(2, android.os.Bundle().apply {
                            putString("terminal", "$mode frames=${frames.size} lost=$lost frame_ns=${percentiles(frames)} " +
                                "reply_ns=${percentiles(replies)} allocation_Bps=$rate blocking_gc_ms=$gc")
                        })
                    } finally { target.removeOnFrameMetricsAvailableListener(listener) }
                }
            }
        }
    }

    @Test fun probeColorsFromRealRgbaFrames() = isolatedTest { service ->
        val scan = GraphicsSessions::class.java.getDeclaredMethod("canvasColors", Image::class.java,
            Boolean::class.javaPrimitiveType).apply { isAccessible = true }
        val reader = ImageReader.newInstance(1280, 960, PixelFormat.RGBA_8888, 3)
        val scanner = HandlerThread("TestProbe").apply { start() }
        val worker = Handler(scanner.looper)
        val results = Channel<Result<Pair<Int, Long>>>(Channel.UNLIMITED)
        try {
            val ui = Handler(Looper.getMainLooper())
            val callback = ImageReader.OnImageAvailableListener { source ->
                val start = System.nanoTime()
                val frame = source.acquireLatestImage() ?: return@OnImageAvailableListener
                results.trySend(runCatching {
                    val mask = frame.use { scan.invoke(service.graphics, it, true) as Int }
                    mask to (System.nanoTime() - start)
                })
            }
            val mainSamples = mutableListOf<Long>()
            val workerSamples = mutableListOf<Long>()
            val surface = reader.surface
            val paint = android.graphics.Paint().apply { color = Color.RED }
            repeat(60) { i ->
                val main = i % 2 == 0
                reader.setOnImageAvailableListener(callback, if (main) ui else worker)
                val canvas = surface.lockCanvas(null)
                try {
                    canvas.drawColor(intArrayOf(Color.BLACK, Color.BLUE, Color.GREEN)[i % 3])
                    canvas.drawRect(0f, 0f, 640f, 960f, paint)
                } finally { surface.unlockCanvasAndPost(canvas) }
                val (mask, elapsed) = withTimeout(3000) { results.receive().getOrThrow() }
                assertEquals(i % 3, mask)
                if (i >= 12) (if (main) mainSamples else workerSamples).add(elapsed)
            }
            InstrumentationRegistry.getInstrumentation().sendStatus(2, android.os.Bundle().apply {
                putString("scan_ns", "main=${percentiles(mainSamples)} worker=${percentiles(workerSamples)}")
            })
        } finally {
            reader.setOnImageAvailableListener(null, null)
            worker.post { reader.close(); scanner.quit() }
            scanner.join(3000)
            assertFalse(scanner.isAlive)
        }
    }

    @Test fun displayPolicySwitchBeforeReservation() = isolatedTest { service ->
        withContext(Dispatchers.Main) {
            val graphics = service.graphics
            repeat(2) {
                service.switchBackend(LinuxBackendChoice.UML)
                graphics.prepare(false)
                val old = GraphicsTab(-1, UUID.randomUUID().toString(), "active", false)
                graphics.tabs.add(old)
                try {
                    service.switchBackend(LinuxBackendChoice.TAWCROOT)
                    assertEquals(LinuxBackendChoice.UML, service.backendChoice)
                    assertFalse(graphics.restoreTawcDisplay())
                } finally { graphics.tabs.remove(old) }
                service.switchBackend(LinuxBackendChoice.TAWCROOT)
                assertEquals(LinuxBackendChoice.TAWCROOT, service.backendChoice)
                val reservations = List(2) { GraphicsTab(it, UUID.randomUUID().toString(), "pending", true) }
                graphics.tabs.addAll(reservations)
                try { graphics.prepare() } finally { graphics.tabs.removeAll(reservations.toSet()) }
            }
        }
    }

    @Test fun shortcutReportsMissingInstallation() = isolatedTest { service ->
        // Redirect only installed() in the test process. Never move the actual Debian marker.
        val key = UUID.randomUUID().toString()
        val marker = LinuxEnvironment::class.java.getDeclaredField("marker").apply { isAccessible = true }
        val original = marker.get(service.linux)
        val request = Intent(WindowLinks.REOPEN, Uri.parse("mobile-terminal://tab/$key"), context,
            TabWindowActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        fun prompt(node: SemanticsNode): Boolean = node.config.getOrNull(SemanticsProperties.Text)
            ?.any { it.text.contains("请先在 Mobile Terminal 主界面安装 Debian") } == true || node.children.any(::prompt)
        try {
            withContext(Dispatchers.Main) {
                service.switchBackend(LinuxBackendChoice.UML)
                marker.set(service.linux, File(context.cacheDir, "missing-$key"))
                service.switchBackend(LinuxBackendChoice.TAWCROOT)
                check(service.installation == Installation.Absent)
                WindowLinks(context).save(key, TabLaunch.Shell(DEBIAN_HOME))
            }
            ActivityScenario.launch<TabWindowActivity>(request).use { window ->
                var found = false
                withTimeout(6000) {
                    while (!found) {
                        delay(80)
                        window.onActivity { activity ->
                            val decor = activity.window.decorView as android.view.ViewGroup
                            found = decor.descendants.filterIsInstance<RootForTest>()
                                .any { prompt(it.semanticsOwner.rootSemanticsNode) }
                            assertTrue(service.tabs.isEmpty())
                        }
                    }
                }
            }
        } finally {
            withContext(Dispatchers.Main) {
                marker.set(service.linux, original)
                service.switchBackend(LinuxBackendChoice.UML)
            }
            context.getSharedPreferences("tab_shortcuts", Context.MODE_PRIVATE).edit().remove(key).commit()
        }
    }

    @Test fun delayedShortcutReclaimsOneSessionAcrossRecreation() = isolatedTest { service ->
        val key = UUID.randomUUID().toString()
        val gate = Job()
        val field = TerminalService::class.java.getDeclaredField("startup").apply { isAccessible = true }
        val startup = field.get(service)
        val request = Intent(WindowLinks.REOPEN, Uri.parse("mobile-terminal://tab/$key"), context,
            TabWindowActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        try {
            withContext(Dispatchers.Main) {
                service.switchBackend(LinuxBackendChoice.TAWCROOT)
                check(service.installation == Installation.Ready)
                WindowLinks(context).save(key, TabLaunch.Shell(DEBIAN_HOME))
                field.set(service, gate)
            }
            ActivityScenario.launch<TabWindowActivity>(request).use { window ->
                window.recreate()
                window.onActivity {
                    InstrumentationRegistry.getInstrumentation().callActivityOnNewIntent(it, Intent(request))
                }
                delay(550)
                withContext(Dispatchers.Main) { assertTrue(service.tabs.isEmpty()) }
                gate.complete()
                val tab = withContext(Dispatchers.Main) {
                    withTimeout(20000) { while (service.tabs.singleOrNull()?.ready != true) delay(50) }
                    service.tabs.single()
                }
                window.recreate()
                window.onActivity { activity ->
                    assertSame(tab, service.tabs.single())
                    assertTrue(service.ownsWindow(tab.id, activity.taskId))
                }
            }
        } finally {
            gate.complete()
            field.set(service, startup)
            context.getSharedPreferences("tab_shortcuts", Context.MODE_PRIVATE).edit().remove(key).commit()
        }
    }
}
